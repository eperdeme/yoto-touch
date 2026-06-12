// yoto_api.cpp — Direct Yoto cloud API client, ESP-IDF port.
// All functions are blocking; call from the net task only.
//
// Ported from the S3/Arduino implementation. The token-refresh state machine
// is preserved exactly: only an explicit OAuth rejection clears stored tokens;
// network/5xx errors retry with backoff and KEEP the token (rotating refresh
// tokens — losing one to a transient error forces a family-wide re-login).
#include "yoto_api.h"

#include <cctype>
#include <cstring>
#include <ctime>
#include <algorithm>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "esp_heap_caps.h"
#include "esp_log.h"

#include <ArduinoJson.h>
#include <pngle.h>

#include "http_util.h"
#include "storage/sd_cache.h"
#include "app/config.h"
#include "secrets.h"

#ifndef YOTO_CLIENT_ID
#error "Define YOTO_CLIENT_ID in main/secrets.h (get one at https://dashboard.yoto.dev/)"
#endif

static const char *TAG = "yoto";

static const char *AUTH_BASE = "https://login.yotoplay.com";
static const char *API_BASE  = "https://api.yotoplay.com";
static const char *YOTO_AUDIENCE = "https://api.yotoplay.com";

// Only scopes defined on the Yoto dev portal.
static const char *SCOPES = "offline_access family:library:view family:devices:view "
                            "family:devices:control user:content:view";

// ---------- small helpers ----------

class PsramJsonAllocator : public ArduinoJson::Allocator {
  public:
    void *allocate(size_t size) override {
        return heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }
    void deallocate(void *ptr) override { heap_caps_free(ptr); }
    void *reallocate(void *ptr, size_t newSize) override {
        return heap_caps_realloc(ptr, newSize, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }
};
static PsramJsonAllocator s_jsonAllocator;

static bool contains(const std::string &hay, const char *needle) {
    return hay.find(needle) != std::string::npos;
}

static void toLowerInPlace(std::string &s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return (char)std::tolower(c); });
}

static std::string urlEncode(const std::string &s) {
    static const char *hex = "0123456789ABCDEF";
    std::string out;
    out.reserve(s.size() * 3);
    for (unsigned char c : s) {
        if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            out += (char)c;
        } else {
            out += '%';
            out += hex[c >> 4];
            out += hex[c & 0xF];
        }
    }
    return out;
}

static std::string jsonString(JsonVariantConst v) {
    if (v.isNull()) return "";
    if (v.is<const char *>()) {
        const char *s = v.as<const char *>();
        return s ? s : "";
    }
    if (v.is<int>()) return std::to_string(v.as<int>());
    return "";
}

// ---------- token storage (NVS) ----------

static std::string s_accessToken;
static std::string s_refreshToken;
static uint32_t s_tokenExpiresAt = 0;   // absolute epoch seconds, 0 = unknown
static std::string s_deviceId;
static SemaphoreHandle_t s_authMtx = nullptr;

static void lockAuth()   { if (s_authMtx) xSemaphoreTake(s_authMtx, portMAX_DELAY); }
static void unlockAuth() { if (s_authMtx) xSemaphoreGive(s_authMtx); }

// SNTP is started after WiFi connects; time() is only trustworthy once synced.
static const time_t CLOCK_VALID_THRESHOLD = 1700000000;  // 2023-11-14
static time_t nowEpoch() { return time(nullptr); }
static bool clockValid() { return nowEpoch() > CLOCK_VALID_THRESHOLD; }

static const char *kNvsNamespace = "yoto_auth";

static std::string nvsGetStr(nvs_handle_t h, const char *key) {
    size_t len = 0;
    if (nvs_get_str(h, key, nullptr, &len) != ESP_OK || len == 0) return "";
    std::string out(len, '\0');
    if (nvs_get_str(h, key, &out[0], &len) != ESP_OK) return "";
    if (!out.empty() && out.back() == '\0') out.pop_back();
    return out;
}

static void saveTokens() {
    nvs_handle_t h;
    if (nvs_open(kNvsNamespace, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_str(h, "access", s_accessToken.c_str());
    nvs_set_str(h, "refresh", s_refreshToken.c_str());
    nvs_set_u32(h, "expires", s_tokenExpiresAt);
    nvs_set_str(h, "device", s_deviceId.c_str());
    nvs_commit(h);
    nvs_close(h);
}

static void loadTokens() {
    nvs_handle_t h;
    if (nvs_open(kNvsNamespace, NVS_READONLY, &h) != ESP_OK) return;
    s_accessToken = nvsGetStr(h, "access");
    s_refreshToken = nvsGetStr(h, "refresh");
    // Restore the persisted absolute expiry; avoids a needless token rotation
    // on every boot.
    if (nvs_get_u32(h, "expires", &s_tokenExpiresAt) != ESP_OK) s_tokenExpiresAt = 0;
    s_deviceId = nvsGetStr(h, "device");
    nvs_close(h);
}

static void clearTokensUnlocked() {
    s_accessToken.clear();
    s_refreshToken.clear();
    s_tokenExpiresAt = 0;
    s_deviceId.clear();
    nvs_handle_t h;
    if (nvs_open(kNvsNamespace, NVS_READWRITE, &h) == ESP_OK) {
        nvs_erase_all(h);
        nvs_commit(h);
        nvs_close(h);
    }
}

static std::string accessTokenSnapshot() {
    lockAuth();
    std::string token = s_accessToken;
    unlockAuth();
    return token;
}

void yotoApiInit() {
    if (!s_authMtx) s_authMtx = xSemaphoreCreateMutex();
    loadTokens();
    ESP_LOGI(TAG, "tokens loaded, have_access=%d have_refresh=%d device=%s",
             !s_accessToken.empty(), !s_refreshToken.empty(),
             s_deviceId.empty() ? "(none)" : s_deviceId.c_str());
}

bool yotoAuthReady() {
    lockAuth();
    bool ready = !s_refreshToken.empty();
    unlockAuth();
    return ready;
}

void yotoClearTokens() {
    lockAuth();
    clearTokensUnlocked();
    unlockAuth();
}

// ---------- Device Code Flow ----------

DeviceCodeResult yotoStartDeviceFlow() {
    DeviceCodeResult res;

    std::string body = "client_id=" + std::string(YOTO_CLIENT_ID) +
                       "&scope=" + urlEncode(SCOPES) +
                       "&audience=" + urlEncode(YOTO_AUDIENCE);
    HttpResponse resp = httpPost(std::string(AUTH_BASE) + "/oauth/device/code",
                                 body, "application/x-www-form-urlencoded");
    if (resp.status != 200) {
        ESP_LOGW(TAG, "device code request failed: %d", resp.status);
        return res;
    }

    JsonDocument doc(&s_jsonAllocator);
    if (deserializeJson(doc, resp.body) != DeserializationError::Ok) return res;

    res.deviceCode = jsonString(doc["device_code"]);
    res.userCode = jsonString(doc["user_code"]);
    res.verificationUri = jsonString(doc["verification_uri"]);
    res.verificationUriComplete = jsonString(doc["verification_uri_complete"]);
    res.interval = doc["interval"] | 5;
    res.expiresIn = doc["expires_in"] | 300;
    res.ok = !res.deviceCode.empty();

    ESP_LOGI(TAG, "device code: user_code=%s uri=%s",
             res.userCode.c_str(), res.verificationUri.c_str());
    return res;
}

std::string yotoPollDeviceFlow(const std::string &deviceCode) {
    std::string body = "grant_type=urn%3Aietf%3Aparams%3Aoauth%3Agrant-type%3Adevice_code"
                       "&device_code=" + deviceCode +
                       "&client_id=" + std::string(YOTO_CLIENT_ID);
    HttpResponse resp = httpPost(std::string(AUTH_BASE) + "/oauth/token",
                                 body, "application/x-www-form-urlencoded");

    if (resp.status == 200) {
        JsonDocument doc(&s_jsonAllocator);
        if (deserializeJson(doc, resp.body) != DeserializationError::Ok) return "error";
        lockAuth();
        s_accessToken = jsonString(doc["access_token"]);
        std::string newRefresh = jsonString(doc["refresh_token"]);
        if (!newRefresh.empty()) s_refreshToken = newRefresh;
        int expiresIn = doc["expires_in"] | 3600;
        s_tokenExpiresAt = clockValid() ? (uint32_t)(nowEpoch() + expiresIn - 60) : 0;
        saveTokens();
        unlockAuth();
        ESP_LOGI(TAG, "authorized! tokens saved.");
        return "authorized";
    }

    if (resp.status == 403) {
        JsonDocument doc(&s_jsonAllocator);
        if (deserializeJson(doc, resp.body) == DeserializationError::Ok) {
            std::string err = jsonString(doc["error"]);
            if (err == "authorization_pending" || err == "slow_down") return "pending";
            if (err == "expired_token") return "expired";
        }
    }

    ESP_LOGW(TAG, "poll failed: %d %s", resp.status, resp.body.c_str());
    return "error";
}

// ---------- Token refresh ----------

// Outcome of a single refresh POST. The distinction matters: a dropped/timed-out
// response (NetworkError) must NOT clear the stored refresh token, otherwise a
// transient TLS hiccup permanently breaks the rotating-token chain and forces a
// re-login. Only an explicit auth rejection means the token is truly dead.
enum class RefreshResult { Success, NetworkError, AuthRejected, OtherError };

// Performs one refresh attempt. Caller must hold the auth lock.
static RefreshResult refreshAttempt() {
    std::string body = "grant_type=refresh_token"
                       "&client_id=" + std::string(YOTO_CLIENT_ID) +
                       "&refresh_token=" + urlEncode(s_refreshToken);
    HttpResponse resp = httpPost(std::string(AUTH_BASE) + "/oauth/token",
                                 body, "application/x-www-form-urlencoded");

    // status < 0 means the request never completed (timeout, connection reset,
    // TLS failure). The server may or may not have rotated the token; treat as
    // transient and keep what we have.
    if (resp.status < 0) {
        ESP_LOGW(TAG, "refresh network error");
        return RefreshResult::NetworkError;
    }

    if (resp.status == 200) {
        JsonDocument doc(&s_jsonAllocator);
        if (deserializeJson(doc, resp.body) != DeserializationError::Ok) {
            ESP_LOGW(TAG, "refresh 200 but JSON parse failed");
            return RefreshResult::OtherError;
        }
        std::string newAccess = jsonString(doc["access_token"]);
        if (newAccess.empty()) return RefreshResult::OtherError;
        s_accessToken = newAccess;
        // Yoto (Auth0) rotates refresh tokens: persist the new one immediately.
        std::string newRefresh = jsonString(doc["refresh_token"]);
        if (!newRefresh.empty()) s_refreshToken = newRefresh;
        int expiresIn = doc["expires_in"] | 3600;
        s_tokenExpiresAt = clockValid() ? (uint32_t)(nowEpoch() + expiresIn - 60) : 0;
        saveTokens();
        ESP_LOGI(TAG, "token refreshed");
        return RefreshResult::Success;
    }

    // A 4xx with an explicit OAuth auth error means the refresh token is dead.
    // Anything else (5xx, unexpected body) is treated as transient.
    bool authRejected = (resp.status == 400 || resp.status == 401 || resp.status == 403) &&
                        (contains(resp.body, "invalid_grant") ||
                         contains(resp.body, "unauthorized_client") ||
                         contains(resp.body, "invalid_client"));
    ESP_LOGW(TAG, "refresh failed: %d %s", resp.status, resp.body.c_str());
    return authRejected ? RefreshResult::AuthRejected : RefreshResult::OtherError;
}

static bool refreshTokenUnlocked() {
    if (s_refreshToken.empty()) return false;

    // Retry transient failures. Auth0 honours a small reuse-leeway window after
    // a rotation, so an immediate retry with the same token often succeeds even
    // if the previous response was lost in flight.
    const int kMaxAttempts = 3;
    for (int attempt = 1; attempt <= kMaxAttempts; attempt++) {
        RefreshResult r = refreshAttempt();
        if (r == RefreshResult::Success) return true;
        if (r == RefreshResult::AuthRejected) {
            ESP_LOGW(TAG, "refresh token rejected; clearing stored auth");
            clearTokensUnlocked();
            return false;
        }
        if (attempt < kMaxAttempts) {
            ESP_LOGW(TAG, "refresh transient failure, retry %d/%d", attempt + 1, kMaxAttempts);
            vTaskDelay(pdMS_TO_TICKS(1000UL * attempt));
        }
    }
    // Exhausted retries on a transient error: keep the token so a later attempt
    // or a reboot can recover. Never clear here.
    ESP_LOGW(TAG, "refresh failed after retries; keeping token for later");
    return false;
}

static bool forceRefreshToken() {
    lockAuth();
    bool ok = refreshTokenUnlocked();
    unlockAuth();
    return ok;
}

bool yotoEnsureToken() {
    lockAuth();
    bool ok = true;
    // Refresh proactively only when we have no access token, or when the clock
    // is trustworthy and the token has actually expired. When the clock hasn't
    // synced yet we rely on the 401/403 retry path in apiGet/apiPost rather
    // than rotating the refresh token on every boot.
    bool needRefresh = s_accessToken.empty();
    if (!needRefresh && clockValid() && s_tokenExpiresAt != 0 &&
        (uint32_t)nowEpoch() >= s_tokenExpiresAt) {
        needRefresh = true;
    }
    if (needRefresh) ok = refreshTokenUnlocked();
    unlockAuth();
    return ok;
}

std::string yotoGetAccessToken() {
    return accessTokenSnapshot();
}

// ---------- API helpers ----------

static HttpHeaders authHeaders() {
    return {{"Authorization", "Bearer " + accessTokenSnapshot()}};
}

static std::string apiGet(const std::string &path, int timeoutMs = 15000) {
    if (!yotoEnsureToken()) return "";

    ESP_LOGI(TAG, "apiGet %s internal_free=%u", path.c_str(),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));

    HttpResponse resp = httpGet(std::string(API_BASE) + path, authHeaders(), timeoutMs);
    if (resp.status == 401 || resp.status == 403) {
        // Token might be stale; try refresh once. Yoto sometimes reports an
        // expired/invalid bearer as 403 instead of 401.
        if (forceRefreshToken()) {
            resp = httpGet(std::string(API_BASE) + path, authHeaders(), timeoutMs);
        }
    }
    if (resp.status != 200) {
        ESP_LOGW(TAG, "GET %s -> %d", path.c_str(), resp.status);
        return "";
    }
    return std::move(resp.body);
}

static bool apiPost(const std::string &path, const std::string &jsonBody = "{}") {
    if (!yotoEnsureToken()) return false;

    HttpResponse resp = httpPost(std::string(API_BASE) + path, jsonBody,
                                 "application/json", authHeaders(), 10000);
    if (resp.status == 401 || resp.status == 403) {
        if (forceRefreshToken()) {
            resp = httpPost(std::string(API_BASE) + path, jsonBody,
                            "application/json", authHeaders(), 10000);
        }
    }
    if (resp.status < 200 || resp.status >= 300) {
        ESP_LOGW(TAG, "POST %s -> %d", path.c_str(), resp.status);
        return false;
    }
    return true;
}

// ---------- Devices ----------

bool yotoListDevices(std::vector<YotoDevice> &out) {
    std::string body = apiGet("/device-v2/devices/mine");
    if (body.empty()) return false;

    JsonDocument doc(&s_jsonAllocator);
    if (deserializeJson(doc, body) != DeserializationError::Ok) return false;

    JsonArrayConst devices = doc["devices"].as<JsonArrayConst>();
    out.clear();
    for (JsonObjectConst d : devices) {
        YotoDevice dev;
        dev.deviceId = jsonString(d["deviceId"]);
        dev.name = jsonString(d["name"]);
        if (dev.name.empty()) dev.name = "Player";
        dev.online = d["online"] | false;
        out.push_back(std::move(dev));
    }
    return true;
}

std::string yotoGetDeviceId() {
    lockAuth();
    std::string cached = s_deviceId;
    unlockAuth();
    if (!cached.empty()) return cached;

    std::vector<YotoDevice> devs;
    if (!yotoListDevices(devs) || devs.empty()) return "";
    std::string selected = devs[0].deviceId;
    lockAuth();
    s_deviceId = selected;
    saveTokens();
    unlockAuth();
    ESP_LOGI(TAG, "auto-selected device: %s (%s)", selected.c_str(), devs[0].name.c_str());
    return selected;
}

// ---------- Library ----------

// PSRAM-backed growable body buffer for the multi-hundred-KB library JSON.
using LibraryBody = PsramString;

static bool fetchLibraryPath(const char *path, LibraryBody &body) {
    body.clear();
    if (!yotoEnsureToken()) return false;

    // httpGet collects into std::string (internal-heap leaning); for the large
    // library body we copy into PSRAM-backed storage right away.
    HttpResponse resp = httpGet(std::string(API_BASE) + path, authHeaders(), 30000);
    if (resp.status == 401 || resp.status == 403) {
        ESP_LOGW(TAG, "library GET %s -> %d, refreshing token", path, resp.status);
        if (!forceRefreshToken()) return false;
        resp = httpGet(std::string(API_BASE) + path, authHeaders(), 30000);
    }
    if (resp.status != 200 || resp.body.empty()) {
        ESP_LOGW(TAG, "library GET %s -> %d", path, resp.status);
        return false;
    }
    body.assign(resp.body.data(), resp.body.size());
    ESP_LOGI(TAG, "library %s body: %u bytes", path, (unsigned)body.size());
    return true;
}

static std::string fnv1aHex(const char *data, size_t len) {
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < len; i++) {
        h ^= (uint8_t)data[i];
        h *= 16777619u;
    }
    char buf[12];
    snprintf(buf, sizeof(buf), "%08lx", (unsigned long)h);
    return buf;
}

static void allowTimestampFields(JsonVariant v) {
    v["createdAt"] = true;
    v["created_at"] = true;
    v["created"] = true;
    v["addedAt"] = true;
    v["added_at"] = true;
    v["dateCreated"] = true;
    v["date_created"] = true;
    v["lastPlayedAt"] = true;
    v["last_played_at"] = true;
    v["playedAt"] = true;
    v["lastPlayed"] = true;
    v["lastPlayedDate"] = true;
    v["last_played"] = true;
}

static void allowLibraryCardFields(JsonVariant v) {
    v["cardId"] = true;
    v["contentId"] = true;
    v["id"] = true;
    v["shareType"] = true;
    v["playbackType"] = true;
    v["contentType"] = true;
    v["type"] = true;
    v["title"] = true;
    v["name"] = true;
    v["metadata"]["author"] = true;
    v["metadata"]["cover"]["imageS"] = true;
    v["metadata"]["cover"]["imageL"] = true;
    v["metadata"]["genre"] = true;
    v["metadata"]["media"]["duration"] = true;
    v["metadata"]["note"] = true;
    v["metadata"]["series"] = true;
    v["metadata"]["sequence_number"] = true;
    v["metadata"]["duration"] = true;
    v["metadata"]["playbackType"] = true;
    v["metadata"]["contentType"] = true;
    v["metadata"]["type"] = true;

    v["content"]["cardId"] = true;
    v["content"]["contentId"] = true;
    v["content"]["id"] = true;
    v["content"]["title"] = true;
    v["content"]["name"] = true;
    v["content"]["author"] = true;
    v["content"]["cover"]["imageS"] = true;
    v["content"]["cover"]["imageL"] = true;
    v["content"]["playbackType"] = true;
    v["content"]["contentType"] = true;
    v["content"]["type"] = true;
    v["content"]["metadata"]["author"] = true;
    v["content"]["metadata"]["cover"]["imageS"] = true;
    v["content"]["metadata"]["cover"]["imageL"] = true;
    v["content"]["metadata"]["genre"] = true;
    v["content"]["metadata"]["media"]["duration"] = true;
    v["content"]["metadata"]["note"] = true;
    v["content"]["metadata"]["series"] = true;
    v["content"]["metadata"]["sequence_number"] = true;
    v["content"]["metadata"]["duration"] = true;
    v["content"]["metadata"]["playbackType"] = true;
    v["content"]["metadata"]["contentType"] = true;
    v["content"]["metadata"]["type"] = true;

    v["card"]["cardId"] = true;
    v["card"]["contentId"] = true;
    v["card"]["id"] = true;
    v["card"]["title"] = true;
    v["card"]["name"] = true;
    v["card"]["author"] = true;
    v["card"]["cover"]["imageS"] = true;
    v["card"]["cover"]["imageL"] = true;
    v["card"]["content"]["cover"]["imageS"] = true;
    v["card"]["content"]["cover"]["imageL"] = true;
    v["card"]["content"]["playbackType"] = true;
    v["card"]["content"]["contentType"] = true;
    v["card"]["content"]["type"] = true;
    v["card"]["metadata"]["author"] = true;
    v["card"]["metadata"]["cover"]["imageS"] = true;
    v["card"]["metadata"]["cover"]["imageL"] = true;
    v["card"]["metadata"]["genre"] = true;
    v["card"]["metadata"]["media"]["duration"] = true;
    v["card"]["metadata"]["note"] = true;
    v["card"]["metadata"]["series"] = true;
    v["card"]["metadata"]["sequence_number"] = true;
    v["card"]["metadata"]["duration"] = true;
    v["card"]["metadata"]["playbackType"] = true;
    v["card"]["metadata"]["contentType"] = true;
    v["card"]["metadata"]["type"] = true;

    allowTimestampFields(v);
    allowTimestampFields(v["metadata"]);
    allowTimestampFields(v["content"]);
    allowTimestampFields(v["content"]["metadata"]);
    allowTimestampFields(v["card"]);
    allowTimestampFields(v["card"]["metadata"]);
    allowTimestampFields(v["card"]["content"]);
    allowTimestampFields(v["card"]["content"]["metadata"]);
}

static std::string firstString(JsonObjectConst a, JsonObjectConst b,
                               const char *k1, const char *k2 = nullptr, const char *k3 = nullptr) {
    const char *keys[3] = { k1, k2, k3 };
    for (int i = 0; i < 3; i++) {
        if (!keys[i]) continue;
        std::string v = jsonString(a[keys[i]]);
        if (!v.empty()) return v;
        v = jsonString(b[keys[i]]);
        if (!v.empty()) return v;
    }
    return "";
}

static int firstInt(JsonObjectConst a, JsonObjectConst b,
                    const char *k1, const char *k2 = nullptr) {
    if (!a[k1].isNull()) return a[k1] | 0;
    if (!b[k1].isNull()) return b[k1] | 0;
    if (k2) {
        if (!a[k2].isNull()) return a[k2] | 0;
        if (!b[k2].isNull()) return b[k2] | 0;
    }
    return 0;
}

static bool keyIs(const char *key, const char *k1, const char *k2 = nullptr, const char *k3 = nullptr) {
    if (!key) return false;
    return (k1 && strcmp(key, k1) == 0) ||
           (k2 && strcmp(key, k2) == 0) ||
           (k3 && strcmp(key, k3) == 0);
}

static std::string findStringRecursive(JsonVariantConst v, const char *k1,
                                       const char *k2 = nullptr, const char *k3 = nullptr) {
    if (v.is<JsonObjectConst>()) {
        JsonObjectConst obj = v.as<JsonObjectConst>();
        for (JsonPairConst kv : obj) {
            if (keyIs(kv.key().c_str(), k1, k2, k3)) {
                std::string val = jsonString(kv.value());
                if (!val.empty()) return val;
            }
        }
        for (JsonPairConst kv : obj) {
            std::string val = findStringRecursive(kv.value(), k1, k2, k3);
            if (!val.empty()) return val;
        }
    } else if (v.is<JsonArrayConst>()) {
        for (JsonVariantConst item : v.as<JsonArrayConst>()) {
            std::string val = findStringRecursive(item, k1, k2, k3);
            if (!val.empty()) return val;
        }
    }
    return "";
}

static int findIntRecursive(JsonVariantConst v, const char *k1,
                            const char *k2 = nullptr, const char *k3 = nullptr) {
    if (v.is<JsonObjectConst>()) {
        JsonObjectConst obj = v.as<JsonObjectConst>();
        for (JsonPairConst kv : obj) {
            if (keyIs(kv.key().c_str(), k1, k2, k3) && kv.value().is<int>())
                return kv.value().as<int>();
        }
        for (JsonPairConst kv : obj) {
            int val = findIntRecursive(kv.value(), k1, k2, k3);
            if (val > 0) return val;
        }
    } else if (v.is<JsonArrayConst>()) {
        for (JsonVariantConst item : v.as<JsonArrayConst>()) {
            int val = findIntRecursive(item, k1, k2, k3);
            if (val > 0) return val;
        }
    }
    return 0;
}

static JsonObjectConst nestedObject(JsonObjectConst outer, const char *name) {
    return outer[name].as<JsonObjectConst>();
}

static std::string coverUrlFrom(JsonObjectConst card, JsonObjectConst meta) {
    JsonObjectConst cover = nestedObject(meta, "cover");
    std::string url = firstString(cover, card, "imageS", "imageL", "image");
    if (!url.empty()) return url;
    url = firstString(cover, card, "imageUrl", "coverUrl", "coverImage");
    if (!url.empty()) return url;
    JsonObjectConst cardCover = nestedObject(card, "cover");
    url = firstString(cardCover, meta, "imageS", "imageL", "image");
    if (!url.empty()) return url;
    JsonObjectConst content = nestedObject(card, "content");
    JsonObjectConst contentCover = nestedObject(content, "cover");
    return firstString(contentCover, content, "imageS", "imageL", "image");
}

static JsonObjectConst cardContentObject(JsonObjectConst outer) {
    JsonObjectConst card = outer["card"].as<JsonObjectConst>();
    if (!card.isNull()) return card;
    JsonObjectConst content = outer["content"].as<JsonObjectConst>();
    if (!content.isNull()) return content;
    return outer;
}

static std::string languageFrom(JsonObjectConst meta, JsonObjectConst card) {
    std::string lang = firstString(meta, card, "language", "locale");
    if (!lang.empty()) return lang;
    JsonArrayConst langs = meta["languages"].as<JsonArrayConst>();
    if (!langs.isNull() && langs.size() > 0) return jsonString(langs[0]);
    return "";
}

struct SeriesInfo {
    std::string series;
    int sequenceNumber = -1;
};

static SeriesInfo parseSeries(JsonObjectConst meta) {
    SeriesInfo out;
    std::string note = jsonString(meta["note"]);
    size_t hashPos = note.rfind('#');
    if (hashPos != std::string::npos && hashPos > 0) {
        out.series = note.substr(0, hashPos);
        // trim
        while (!out.series.empty() && out.series.back() == ' ') out.series.pop_back();
        size_t start = out.series.find_first_not_of(' ');
        if (start != std::string::npos) out.series = out.series.substr(start);
        out.sequenceNumber = atoi(note.c_str() + hashPos + 1);
    } else {
        out.series = jsonString(meta["series"]);
        out.sequenceNumber = meta["sequence_number"] | -1;
    }
    return out;
}

static std::string playbackTypeFrom(JsonObjectConst outer, JsonObjectConst card, JsonObjectConst meta) {
    JsonObjectConst content = nestedObject(card, "content");
    JsonObjectConst contentMeta = nestedObject(content, "metadata");
    std::string type = firstString(outer, card, "playbackType", "contentType");
    if (!type.empty()) return type;
    type = firstString(content, contentMeta, "playbackType", "contentType");
    if (!type.empty()) return type;
    type = firstString(meta, outer, "playbackType", "contentType");
    if (!type.empty()) return type;
    type = firstString(content, contentMeta, "type");
    if (!type.empty()) return type;
    type = firstString(meta, card, "type");
    if (!type.empty()) return type;
    return jsonString(outer["type"]);
}

static bool spanContains(const char *start, size_t len, const std::string &needle) {
    if (!start || needle.empty() || len < needle.size()) return false;
    const char first = needle[0];
    const size_t n = needle.size();
    for (size_t i = 0; i + n <= len; i++) {
        if (start[i] == first && memcmp(start + i, needle.c_str(), n) == 0) return true;
    }
    return false;
}

// Walks the "cards" array in raw JSON, invoking fn(objStart, objLen) for each
// top-level object. Shared by sidecar caching, card extraction and parsing.
template <typename Fn>
static bool forEachCardObject(const char *json, size_t len, Fn fn) {
    if (!json || !len) return false;
    const char *cardsKey = strstr(json, "\"cards\"");
    if (!cardsKey) return false;
    const char *array = strchr(cardsKey, '[');
    if (!array) return false;

    bool inString = false, escape = false;
    int depth = 0;
    const char *objStart = nullptr;

    for (const char *p = array + 1; p < json + len; p++) {
        char c = *p;
        if (inString) {
            if (escape) escape = false;
            else if (c == '\\') escape = true;
            else if (c == '"') inString = false;
            continue;
        }
        if (c == '"') { inString = true; continue; }
        if (c == ']' && depth == 0) break;
        if (c == '{') {
            if (depth == 0) objStart = p;
            depth++;
        } else if (c == '}' && depth > 0) {
            depth--;
            if (depth == 0 && objStart) {
                size_t objLen = (size_t)(p - objStart + 1);
                if (!fn(objStart, objLen)) return true;  // early stop
                objStart = nullptr;
            }
        }
    }
    return true;
}

static bool extractLibraryCardObject(const char *json, size_t len,
                                     const std::string &cardId, std::string &out) {
    if (cardId.empty()) return false;
    bool found = false;
    forEachCardObject(json, len, [&](const char *objStart, size_t objLen) {
        if (spanContains(objStart, objLen, cardId)) {
            out.assign(objStart, objLen);
            found = true;
            return false;  // stop
        }
        return true;
    });
    return found;
}

static std::string cardIdFromDetailJson(const std::string &cardJson) {
    JsonDocument filter(&s_jsonAllocator);
    filter["cardId"] = true;
    filter["contentId"] = true;
    filter["id"] = true;
    filter["content"]["cardId"] = true;
    filter["content"]["contentId"] = true;
    filter["content"]["id"] = true;
    filter["card"]["cardId"] = true;
    filter["card"]["contentId"] = true;
    filter["card"]["id"] = true;
    filter["card"]["content"]["cardId"] = true;
    filter["card"]["content"]["contentId"] = true;
    filter["card"]["content"]["id"] = true;

    JsonDocument doc(&s_jsonAllocator);
    if (deserializeJson(doc, cardJson, DeserializationOption::Filter(filter)) !=
        DeserializationError::Ok) return "";
    JsonObjectConst outer = doc.as<JsonObjectConst>();
    JsonObjectConst card = cardContentObject(outer);
    std::string id = firstString(outer, card, "cardId", "contentId", "id");
    if (!id.empty()) return id;
    JsonObjectConst nestedCard = outer["card"].as<JsonObjectConst>();
    if (!nestedCard.isNull()) {
        JsonObjectConst nestedContent = nestedCard["content"].as<JsonObjectConst>();
        id = firstString(nestedCard, nestedContent, "cardId", "contentId", "id");
    }
    return id;
}

static void cacheLibraryDetailSidecars(const char *json, size_t len) {
    if (!sdcache::ready() || !json || !len) return;
    unsigned saved = 0;
    forEachCardObject(json, len, [&](const char *objStart, size_t objLen) {
        std::string cardJson(objStart, objLen);
        std::string id = cardIdFromDetailJson(cardJson);
        if (!id.empty() && sdcache::saveDetailJson(id, cardJson.c_str(), cardJson.size())) saved++;
        vTaskDelay(1);
        return true;
    });
    if (saved) ESP_LOGI(TAG, "cached %u card detail sidecars", saved);
}

static void fillDetailFromObjects(JsonObjectConst card, JsonObjectConst meta,
                                  JsonObjectConst content, YotoCardDetail &out) {
    if (!meta.isNull()) {
        if (out.description.empty())
            out.description = firstString(meta, card, "description", "shortDescription", "summary");
        if (out.author.empty()) out.author = firstString(meta, card, "author", "artist");
        if (out.narrator.empty()) out.narrator = firstString(meta, card, "narrator", "readBy");
        if (out.genre.empty()) out.genre = firstString(meta, card, "genre", "category");
        if (out.language.empty()) out.language = languageFrom(meta, card);
        if (out.duration <= 0) {
            JsonObjectConst media = meta["media"].as<JsonObjectConst>();
            out.duration = firstInt(meta, media, "duration", "durationSeconds");
        }
        if (out.series.empty()) {
            SeriesInfo si = parseSeries(meta);
            out.series = si.series;
            out.sequenceNumber = si.sequenceNumber;
        }
    }
    if (!content.isNull()) {
        JsonObjectConst contentMeta = content["metadata"].as<JsonObjectConst>();
        fillDetailFromObjects(content, contentMeta, JsonObjectConst(), out);
    }
}

static bool parseCardDetailJson(const std::string &cardJson, YotoCardDetail &out) {
    JsonDocument doc(&s_jsonAllocator);
    DeserializationError err = deserializeJson(doc, cardJson);
    if (err != DeserializationError::Ok) {
        ESP_LOGW(TAG, "detail parse error: %s", err.c_str());
        return false;
    }

    JsonObjectConst outer = doc.as<JsonObjectConst>();
    JsonObjectConst card = cardContentObject(outer);
    fillDetailFromObjects(card, card["metadata"].as<JsonObjectConst>(),
                          card["content"].as<JsonObjectConst>(), out);
    fillDetailFromObjects(outer, outer["metadata"].as<JsonObjectConst>(),
                          outer["content"].as<JsonObjectConst>(), out);

    JsonObjectConst nestedCard = outer["card"].as<JsonObjectConst>();
    if (!nestedCard.isNull()) {
        fillDetailFromObjects(nestedCard, nestedCard["metadata"].as<JsonObjectConst>(),
                              nestedCard["content"].as<JsonObjectConst>(), out);
    }

    JsonVariantConst root = doc.as<JsonVariantConst>();
    if (out.description.empty())
        out.description = findStringRecursive(root, "description", "shortDescription", "summary");
    if (out.author.empty()) out.author = findStringRecursive(root, "author", "artist");
    if (out.narrator.empty()) out.narrator = findStringRecursive(root, "narrator", "readBy");
    if (out.genre.empty()) out.genre = findStringRecursive(root, "genre", "category");
    if (out.language.empty()) out.language = findStringRecursive(root, "language", "locale");
    if (out.series.empty()) out.series = findStringRecursive(root, "series");
    if (out.sequenceNumber <= 0)
        out.sequenceNumber = findIntRecursive(root, "sequence_number", "sequenceNumber");
    if (out.duration <= 0) out.duration = findIntRecursive(root, "duration", "durationSeconds");

    ESP_LOGI(TAG, "detail parsed desc=%u author=%u series=%u duration=%d",
             (unsigned)out.description.size(), (unsigned)out.author.size(),
             (unsigned)out.series.size(), out.duration);
    return !out.description.empty() || !out.author.empty() || !out.genre.empty() ||
           !out.series.empty() || out.duration > 0;
}

static bool yotoFetchFamilyLibraryCardDetail(const std::string &cardId, YotoCardDetail &out) {
    std::string cachedJson;
    if (sdcache::loadDetailJson(cardId, cachedJson)) {
        ESP_LOGI(TAG, "detail %s from SD sidecar (%u bytes)", cardId.c_str(),
                 (unsigned)cachedJson.size());
        return parseCardDetailJson(cachedJson, out);
    }

    LibraryBody body;
    if (!fetchLibraryPath("/card/family/library", body)) return false;

    std::string cardJson;
    if (!extractLibraryCardObject(body.data(), body.size(), cardId, cardJson)) {
        ESP_LOGW(TAG, "family detail card not found: %s", cardId.c_str());
        return false;
    }
    sdcache::saveDetailJson(cardId, cardJson.c_str(), cardJson.size());
    return parseCardDetailJson(cardJson, out);
}

static bool parseLibraryCard(JsonObjectConst outer, YotoCard &yc) {
    JsonObjectConst card = cardContentObject(outer);
    JsonObjectConst meta = card["metadata"].as<JsonObjectConst>();
    JsonObjectConst media = meta["media"].as<JsonObjectConst>();

    yc.shareType = jsonString(outer["shareType"]);
    yc.cardId = firstString(outer, card, "cardId", "contentId", "id");
    if (yc.cardId.empty()) return false;

    yc.title = firstString(outer, card, "title", "name");
    if (yc.title.empty()) {
        yc.title = jsonString(meta["title"]);
        if (yc.title.empty()) yc.title = "Untitled";
    }
    yc.author = firstString(meta, card, "author", "artist");
    yc.coverUrl = coverUrlFrom(card, meta);
    yc.playbackType = playbackTypeFrom(outer, card, meta);
    toLowerInPlace(yc.playbackType);
    yc.duration = firstInt(meta, media, "duration", "durationSeconds");
    SeriesInfo si = parseSeries(meta);
    yc.series = si.series;
    yc.sequenceNumber = si.sequenceNumber;

    JsonVariantConst root = outer;
    yc.addedAt = findStringRecursive(root, "createdAt", "created_at", "addedAt");
    if (yc.addedAt.empty())
        yc.addedAt = findStringRecursive(root, "added_at", "dateCreated", "date_created");
    yc.lastPlayedAt = findStringRecursive(root, "lastPlayedAt", "last_played_at", "playedAt");
    if (yc.lastPlayedAt.empty())
        yc.lastPlayedAt = findStringRecursive(root, "lastPlayed", "lastPlayedDate", "last_played");
    return true;
}

// Card-by-card filtered parse with a yield between cards; a single
// full-document parse on the net task can starve IDLE and trip the task WDT.
static bool parseLibraryCardsStreaming(const char *json, size_t len, YotoCardList &out) {
    JsonDocument filter(&s_jsonAllocator);
    allowLibraryCardFields(filter);

    out.clear();
    out.reserve(384);
    unsigned parsed = 0;

    forEachCardObject(json, len, [&](const char *objStart, size_t objLen) {
        JsonDocument doc(&s_jsonAllocator);
        DeserializationError err = deserializeJson(
            doc, objStart, objLen, DeserializationOption::Filter(filter));
        if (err == DeserializationError::Ok) {
            YotoCard yc;
            if (parseLibraryCard(doc.as<JsonObjectConst>(), yc)) {
                out.push_back(std::move(yc));
                parsed++;
            }
        } else {
            ESP_LOGW(TAG, "card parse error at %u: %s", parsed, err.c_str());
        }
        vTaskDelay(1);
        return true;
    });

    ESP_LOGI(TAG, "library streamed parse: %u cards", parsed);
    return parsed > 0;
}

bool yotoFetchLibrary(YotoCardList &out) {
    if (!yotoEnsureToken()) return false;

    ESP_LOGI(TAG, "fetch library, internal=%u psram=%u",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));

    LibraryBody body;
    const char *source = "/card/family/library";
    if (!fetchLibraryPath(source, body)) {
        source = "/content/mine?showdeleted=false";
        if (!fetchLibraryPath(source, body)) return false;
    }

    if (strcmp(source, "/card/family/library") == 0) {
        std::string nextSig = fnv1aHex(body.data(), body.size());
        std::string prevSig;
        if (sdcache::loadDetailsSignature(prevSig) && prevSig == nextSig) {
            ESP_LOGI(TAG, "detail sidecars unchanged (%s)", nextSig.c_str());
        } else {
            cacheLibraryDetailSidecars(body.data(), body.size());
            sdcache::saveDetailsSignature(nextSig);
        }
    }

    if (!parseLibraryCardsStreaming(body.data(), body.size(), out)) {
        ESP_LOGW(TAG, "library parse error: no cards parsed");
        return false;
    }

    ESP_LOGI(TAG, "library %s: %u cards", source, (unsigned)out.size());
    return true;
}

// ---------- Card detail ----------

bool yotoFetchCardDetail(const std::string &cardId, YotoCardDetail &out) {
    out = YotoCardDetail();

    std::string cachedJson;
    if (sdcache::loadDetailJson(cardId, cachedJson)) {
        ESP_LOGI(TAG, "detail %s from SD sidecar (%u bytes)", cardId.c_str(),
                 (unsigned)cachedJson.size());
        return parseCardDetailJson(cachedJson, out);
    }

    std::string body = apiGet("/content/" + cardId);
    if (body.empty()) return yotoFetchFamilyLibraryCardDetail(cardId, out);

    JsonDocument doc(&s_jsonAllocator);
    if (deserializeJson(doc, body) != DeserializationError::Ok) {
        return yotoFetchFamilyLibraryCardDetail(cardId, out);
    }

    // API sometimes wraps as {"card": {...}}
    JsonObjectConst card = doc["card"].as<JsonObjectConst>();
    if (card.isNull()) card = doc.as<JsonObjectConst>();

    JsonObjectConst meta = card["metadata"].as<JsonObjectConst>();
    JsonObjectConst content = card["content"].as<JsonObjectConst>();

    if (!meta.isNull()) {
        out.description = jsonString(meta["description"]);
        out.narrator = jsonString(meta["narrator"]);
        if (out.narrator.empty()) out.narrator = jsonString(meta["readBy"]);
        out.genre = jsonString(meta["genre"]);
        out.author = jsonString(meta["author"]);
        out.series = jsonString(meta["series"]);
        out.language = jsonString(meta["language"]);
        out.sequenceNumber = meta["sequence_number"] | -1;
        out.duration = meta["duration"] | 0;

        if (out.series.empty()) {
            SeriesInfo si = parseSeries(meta);
            out.series = si.series;
            if (si.sequenceNumber > 0) out.sequenceNumber = si.sequenceNumber;
        }
    }

    if (!content.isNull()) {
        JsonArrayConst chapters = content["chapters"].as<JsonArrayConst>();
        out.chapterCount = chapters.size();
        for (JsonObjectConst ch : chapters) {
            JsonArrayConst tracks = ch["tracks"].as<JsonArrayConst>();
            out.trackCount += tracks.size();
        }
    }

    if (out.description.empty()) {
        yotoFetchFamilyLibraryCardDetail(cardId, out);
    }
    return true;
}

// ---------- Player control ----------

bool yotoPlayCard(const std::string &cardId) {
    std::string did = yotoGetDeviceId();
    if (did.empty()) return false;
    std::string payload = "{\"uri\":\"https://yoto.io/" + cardId + "\"}";
    return apiPost("/device-v2/" + did + "/command/card/start", payload);
}

bool yotoPause() {
    std::string did = yotoGetDeviceId();
    if (did.empty()) return false;
    return apiPost("/device-v2/" + did + "/command/card/pause");
}

bool yotoResume() {
    std::string did = yotoGetDeviceId();
    if (did.empty()) return false;
    return apiPost("/device-v2/" + did + "/command/card/resume");
}

bool yotoStop() {
    std::string did = yotoGetDeviceId();
    if (did.empty()) return false;
    return apiPost("/device-v2/" + did + "/command/card/stop");
}

bool yotoSetVolume(int vol) {
    std::string did = yotoGetDeviceId();
    if (did.empty()) return false;
    vol = std::max(0, std::min(100, vol));
    std::string payload = "{\"volume\":" + std::to_string(vol) + "}";
    return apiPost("/device-v2/" + did + "/command/volume/set", payload);
}

// ---------- Cover download + PNG decode ----------

// Dedicated PSRAM scratch for raw PNG downloads.
static uint8_t *s_rawBuf = nullptr;
static const size_t kRawBufSize = 512 * 1024;  // 240px CDN PNGs are typically < 80 KB

static void ensureNetBuffers() {
    if (!s_rawBuf)
        s_rawBuf = (uint8_t *)heap_caps_malloc(kRawBufSize, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

struct PngleCoverDecode {
    uint8_t *rgb565 = nullptr;
    int thumbSize = THUMB_SIZE;
    uint32_t pngW = 0;
    uint32_t pngH = 0;
    int outW = 0;
    int outH = 0;
    int offX = 0;
    int offY = 0;
    bool initialized = false;
    bool done = false;
};

static void pngleCoverInit(pngle_t *pngle, uint32_t w, uint32_t h) {
    PngleCoverDecode *ctx = (PngleCoverDecode *)pngle_get_user_data(pngle);
    if (!ctx) return;

    ctx->pngW = w;
    ctx->pngH = h;
    const int sz = ctx->thumbSize;
    ctx->outW = sz;
    ctx->outH = sz;
    if (w == 0 || h == 0) {
        ctx->outW = 0;
        ctx->outH = 0;
        return;
    }
    // Aspect-preserving letterbox into the square thumb.
    if ((uint64_t)w * sz > (uint64_t)h * sz) {
        ctx->outH = std::max(1, (int)((uint64_t)h * sz / w));
    } else {
        ctx->outW = std::max(1, (int)((uint64_t)w * sz / h));
    }
    ctx->offX = (sz - ctx->outW) / 2;
    ctx->offY = (sz - ctx->outH) / 2;
    memset(ctx->rgb565, 0xFF, (size_t)sz * sz * 2);
    ctx->initialized = true;
}

static void pngleCoverDraw(pngle_t *pngle, uint32_t x, uint32_t y, uint32_t w, uint32_t h,
                           const uint8_t rgba[4]) {
    PngleCoverDecode *ctx = (PngleCoverDecode *)pngle_get_user_data(pngle);
    if (!ctx || !ctx->initialized || !ctx->rgb565 || ctx->pngW == 0 || ctx->pngH == 0) return;

    uint8_t r = rgba[0], g = rgba[1], b = rgba[2], a = rgba[3];
    if (a < 255) {  // blend onto white
        r = (uint8_t)((r * a + 255 * (255 - a)) / 255);
        g = (uint8_t)((g * a + 255 * (255 - a)) / 255);
        b = (uint8_t)((b * a + 255 * (255 - a)) / 255);
    }
    const uint16_t px = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);

    int dx0 = ctx->offX + (int)((uint64_t)x * ctx->outW / ctx->pngW);
    int dy0 = ctx->offY + (int)((uint64_t)y * ctx->outH / ctx->pngH);
    int dx1 = ctx->offX + (int)(((uint64_t)(x + w) * ctx->outW + ctx->pngW - 1) / ctx->pngW);
    int dy1 = ctx->offY + (int)(((uint64_t)(y + h) * ctx->outH + ctx->pngH - 1) / ctx->pngH);

    const int sz = ctx->thumbSize;
    dx0 = std::max(0, std::min(sz, dx0));
    dy0 = std::max(0, std::min(sz, dy0));
    dx1 = std::max(0, std::min(sz, dx1));
    dy1 = std::max(0, std::min(sz, dy1));
    if (dx1 <= dx0 || dy1 <= dy0) return;

    for (int yy = dy0; yy < dy1; yy++) {
        uint8_t *row = ctx->rgb565 + ((size_t)yy * sz + dx0) * 2;
        for (int xx = dx0; xx < dx1; xx++) {
            row[0] = px & 0xFF;
            row[1] = (px >> 8) & 0xFF;
            row += 2;
        }
    }
}

static void pngleCoverDone(pngle_t *pngle) {
    PngleCoverDecode *ctx = (PngleCoverDecode *)pngle_get_user_data(pngle);
    if (ctx) ctx->done = true;
}

// Ask the CDN to scale by WIDTH ONLY so tall book covers aren't cropped; the
// decoder letterboxes into the square thumb.
static std::string appendImageResizeParams(const std::string &url, int width, int quality) {
    std::string base = url;
    std::string kept;
    size_t q = base.find('?');
    if (q != std::string::npos) {
        kept = base.substr(q + 1);
        base = base.substr(0, q);
    }

    std::string out = base;
    bool hasParams = false;
    size_t start = 0;
    while (start < kept.size()) {
        size_t amp = kept.find('&', start);
        if (amp == std::string::npos) amp = kept.size();
        std::string param = kept.substr(start, amp - start);
        size_t eq = param.find('=');
        std::string key = eq != std::string::npos ? param.substr(0, eq) : param;
        if (key != "width" && key != "height" && key != "quality") {
            out += hasParams ? '&' : '?';
            out += param;
            hasParams = true;
        }
        start = amp + 1;
    }
    out += hasParams ? '&' : '?';
    out += "width=" + std::to_string(width) + "&quality=" + std::to_string(quality);
    return out;
}

bool yotoDownloadCover(const std::string &url, uint8_t **outRgb565, int thumbSize) {
    if (outRgb565) *outRgb565 = nullptr;
    if (url.empty() || !outRgb565) return false;
    ensureNetBuffers();
    if (!s_rawBuf) return false;

    const int sz = thumbSize > 0 ? thumbSize : THUMB_SIZE;
    const int quality = sz > 144 ? 85 : 70;
    std::string resizedUrl = appendImageResizeParams(url, sz, quality);

    HttpHeaders headers = {{"Accept", "image/png,image/jpeg,*/*"}};
    int got = httpDownload(resizedUrl, s_rawBuf, kRawBufSize, headers, 20000);
    if (got <= 0) return false;

    if (got < 4 || s_rawBuf[0] != 0x89 || s_rawBuf[1] != 'P' ||
        s_rawBuf[2] != 'N' || s_rawBuf[3] != 'G') {
        ESP_LOGW(TAG, "cover: unknown format (0x%02X 0x%02X)", s_rawBuf[0], s_rawBuf[1]);
        return false;
    }

    uint8_t *rgb565 = (uint8_t *)heap_caps_malloc((size_t)sz * sz * 2,
                                                  MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!rgb565) {
        ESP_LOGW(TAG, "RGB565 alloc failed");
        return false;
    }

    pngle_t *pngle = pngle_new();
    if (!pngle) {
        heap_caps_free(rgb565);
        return false;
    }

    PngleCoverDecode ctx;
    ctx.rgb565 = rgb565;
    ctx.thumbSize = sz;
    pngle_set_user_data(pngle, &ctx);
    pngle_set_init_callback(pngle, pngleCoverInit);
    pngle_set_draw_callback(pngle, pngleCoverDraw);
    pngle_set_done_callback(pngle, pngleCoverDone);

    size_t consumed = 0;
    while (consumed < (size_t)got) {
        size_t chunk = std::min((size_t)1024, (size_t)got - consumed);
        int fed = pngle_feed(pngle, s_rawBuf + consumed, chunk);
        if (fed < 0) {
            ESP_LOGW(TAG, "pngle decode failed: %s", pngle_error(pngle));
            pngle_destroy(pngle);
            heap_caps_free(rgb565);
            return false;
        }
        consumed += (size_t)fed;
        if (fed == 0) {
            // Decoder needs more contiguous data than offered; widen the chunk.
            chunk = std::min((size_t)8192, (size_t)got - consumed);
            fed = pngle_feed(pngle, s_rawBuf + consumed, chunk);
            if (fed <= 0) {
                ESP_LOGW(TAG, "pngle stalled: %s", pngle_error(pngle));
                pngle_destroy(pngle);
                heap_caps_free(rgb565);
                return false;
            }
            consumed += (size_t)fed;
        }
        vTaskDelay(1);
    }

    if (!ctx.initialized || !ctx.done) {
        ESP_LOGW(TAG, "pngle incomplete init=%d done=%d", ctx.initialized, ctx.done);
        pngle_destroy(pngle);
        heap_caps_free(rgb565);
        return false;
    }

    ESP_LOGI(TAG, "PNG %ux%u decoded to %dx%d RGB565",
             (unsigned)ctx.pngW, (unsigned)ctx.pngH, sz, sz);
    pngle_destroy(pngle);
    *outRgb565 = rgb565;
    return true;
}
