// yoto_api.cpp — Direct Yoto cloud API client for ESP32.
// All functions are blocking; call from the net task only.

#include "yoto_api.h"
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <esp_heap_caps.h>
#include <Preferences.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <lvgl.h>
#include <pngle.h>
#include <time.h>
#include "sd_cache.h"

// Auth endpoints
static const char *AUTH_BASE = "https://login.yotoplay.com";
static const char *API_BASE  = "https://api.yotoplay.com";
static const char *YOTO_AUDIENCE = "https://api.yotoplay.com";

// From secrets.h — user must add YOTO_CLIENT_ID
#include "secrets.h"
#ifndef YOTO_CLIENT_ID
#error "Define YOTO_CLIENT_ID in secrets.h (get one at https://dashboard.yoto.dev/)"
#endif

static const char *SCOPES = "offline_access family:library:view family:devices:view "
                            "family:devices:control user:content:view";
static const bool DEVICE_LIMIT_SCOPES_ENABLED = false;

class PsramJsonAllocator : public ArduinoJson::Allocator {
  public:
    void *allocate(size_t size) override {
        return heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }

    void deallocate(void *ptr) override {
        heap_caps_free(ptr);
    }

    void *reallocate(void *ptr, size_t newSize) override {
        return heap_caps_realloc(ptr, newSize, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }
};

static PsramJsonAllocator s_jsonAllocator;
static size_t s_lastLibraryBodyBytes = 0;
static size_t s_lastLibraryJsonBytes = 0;
static size_t s_lastDetailJsonBytes = 0;

// Forward declaration
static String urlEncode(const String &s);

// Token storage in NVS
static String s_accessToken;
static String s_refreshToken;
static unsigned long s_tokenExpiresAt = 0;
static String s_deviceId;
static SemaphoreHandle_t s_authMtx = nullptr;

static void lockAuth() {
    if (s_authMtx) xSemaphoreTake(s_authMtx, portMAX_DELAY);
}

static void unlockAuth() {
    if (s_authMtx) xSemaphoreGive(s_authMtx);
}

// Wall-clock helpers. SNTP is started after WiFi connects (see main.cpp), so
// time() is only trustworthy once it has synced. Token expiry is stored as an
// absolute epoch so it survives reboots and the ~49.7-day millis() wrap.
static const time_t CLOCK_VALID_THRESHOLD = 1700000000; // 2023-11-14

static time_t nowEpoch() {
    return time(nullptr);
}

static bool clockValid() {
    return nowEpoch() > CLOCK_VALID_THRESHOLD;
}

static void saveTokens() {
    Preferences p;
    p.begin("yoto_auth", false);
    p.putString("access", s_accessToken);
    p.putString("refresh", s_refreshToken);
    p.putULong("expires", s_tokenExpiresAt);
    p.putString("device", s_deviceId);
    p.end();
}

static String accessTokenSnapshot() {
    lockAuth();
    String token = s_accessToken;
    unlockAuth();
    return token;
}

static void loadTokens() {
    Preferences p;
    p.begin("yoto_auth", true);
    s_accessToken = p.getString("access", "");
    s_refreshToken = p.getString("refresh", "");
    // Restore the persisted absolute expiry (epoch seconds). Keeping it avoids
    // forcing a needless token rotation on every boot.
    s_tokenExpiresAt = p.getULong("expires", 0);
    s_deviceId = p.getString("device", "");
    p.end();
}

void yotoApiInit() {
    if (!s_authMtx) s_authMtx = xSemaphoreCreateMutex();
    loadTokens();
    Serial.printf("[yoto] tokens loaded, have_access=%d have_refresh=%d device=%s\n",
                  s_accessToken.length() > 0, s_refreshToken.length() > 0,
                  s_deviceId.length() ? s_deviceId.c_str() : "(none)");
}

static void clearTokensUnlocked() {
    s_accessToken = "";
    s_refreshToken = "";
    s_tokenExpiresAt = 0;
    s_deviceId = "";
    Preferences p;
    p.begin("yoto_auth", false);
    p.clear();
    p.end();
}

bool yotoAuthReady() {
    lockAuth();
    bool ready = s_refreshToken.length() > 0;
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
    DeviceCodeResult res = {};
    res.ok = false;

    WiFiClientSecure sec;
    sec.setInsecure();
    HTTPClient http;
    http.begin(sec, String(AUTH_BASE) + "/oauth/device/code");
    http.addHeader("Content-Type", "application/x-www-form-urlencoded");

    String body = "client_id=" + String(YOTO_CLIENT_ID) +
                  "&scope=" + urlEncode(String(SCOPES)) +
                  "&audience=" + urlEncode(String(YOTO_AUDIENCE));

    int code = http.POST(body);
    if (code != 200) {
        Serial.printf("[yoto] device code request failed: %d\n", code);
        http.end();
        return res;
    }

    String resp = http.getString();
    http.end();

    JsonDocument doc(&s_jsonAllocator);
    if (deserializeJson(doc, resp) != DeserializationError::Ok) return res;

    res.deviceCode = doc["device_code"].as<String>();
    res.userCode = doc["user_code"].as<String>();
    res.verificationUri = doc["verification_uri"].as<String>();
    res.verificationUriComplete = doc["verification_uri_complete"].as<String>();
    res.interval = doc["interval"] | 5;
    res.expiresIn = doc["expires_in"] | 300;
    res.ok = true;

    Serial.printf("[yoto] device code: user_code=%s uri=%s\n",
                  res.userCode.c_str(), res.verificationUri.c_str());
    return res;
}

// URL-encode helper (local to this file)
static String urlEncode(const String &s) {
    String out;
    out.reserve(s.length() * 3);
    static const char *hex = "0123456789ABCDEF";
    for (size_t i = 0; i < s.length(); i++) {
        uint8_t c = (uint8_t)s[i];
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

String yotoPollDeviceFlow(const String &deviceCode) {
    WiFiClientSecure sec;
    sec.setInsecure();
    HTTPClient http;
    http.begin(sec, String(AUTH_BASE) + "/oauth/token");
    http.addHeader("Content-Type", "application/x-www-form-urlencoded");

    String body = "grant_type=urn%3Aietf%3Aparams%3Aoauth%3Agrant-type%3Adevice_code"
                  "&device_code=" + deviceCode +
                  "&client_id=" + String(YOTO_CLIENT_ID);

    int code = http.POST(body);
    String resp = http.getString();
    http.end();

    if (code == 200) {
        JsonDocument doc(&s_jsonAllocator);
        if (deserializeJson(doc, resp) != DeserializationError::Ok) return "error";
        lockAuth();
        s_accessToken = doc["access_token"].as<String>();
        s_refreshToken = doc["refresh_token"] | s_refreshToken;
        int expiresIn = doc["expires_in"] | 3600;
        s_tokenExpiresAt = clockValid() ? (unsigned long)(nowEpoch() + expiresIn - 60) : 0;
        saveTokens();
        unlockAuth();
        Serial.println("[yoto] authorized! tokens saved.");
        return "authorized";
    }

    if (code == 403) {
        JsonDocument doc(&s_jsonAllocator);
        if (deserializeJson(doc, resp) == DeserializationError::Ok) {
            String err = doc["error"].as<String>();
            if (err == "authorization_pending" || err == "slow_down") {
                return "pending";
            }
            if (err == "expired_token") return "expired";
        }
    }

    Serial.printf("[yoto] poll failed: %d %s\n", code, resp.c_str());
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
    WiFiClientSecure sec;
    sec.setInsecure();
    HTTPClient http;
    http.begin(sec, String(AUTH_BASE) + "/oauth/token");
    http.addHeader("Content-Type", "application/x-www-form-urlencoded");

    String body = "grant_type=refresh_token"
                  "&client_id=" + String(YOTO_CLIENT_ID) +
                  "&refresh_token=" + urlEncode(s_refreshToken);

    int code = http.POST(body);
    String resp = (code > 0) ? http.getString() : "";
    http.end();

    // code <= 0 means the request never completed (timeout, connection reset,
    // TLS failure). The server may or may not have rotated the token; treat as
    // transient and keep what we have.
    if (code <= 0) {
        Serial.printf("[yoto] refresh network error: %d\n", code);
        return RefreshResult::NetworkError;
    }

    if (code == 200) {
        JsonDocument doc(&s_jsonAllocator);
        if (deserializeJson(doc, resp) != DeserializationError::Ok) {
            Serial.println("[yoto] refresh 200 but JSON parse failed");
            return RefreshResult::OtherError;
        }
        String newAccess = doc["access_token"] | "";
        if (newAccess.length() == 0) return RefreshResult::OtherError;
        s_accessToken = newAccess;
        // Yoto (Auth0) rotates refresh tokens: persist the new one immediately.
        String newRefresh = doc["refresh_token"] | "";
        if (newRefresh.length()) s_refreshToken = newRefresh;
        int expiresIn = doc["expires_in"] | 3600;
        s_tokenExpiresAt = clockValid() ? (unsigned long)(nowEpoch() + expiresIn - 60) : 0;
        saveTokens();
        Serial.println("[yoto] token refreshed");
        return RefreshResult::Success;
    }

    // A 4xx with an explicit OAuth auth error means the refresh token is dead.
    // Anything else (5xx, unexpected body) is treated as transient.
    bool authRejected = (code == 400 || code == 401 || code == 403) &&
                        (resp.indexOf("invalid_grant") >= 0 ||
                         resp.indexOf("unauthorized_client") >= 0 ||
                         resp.indexOf("invalid_client") >= 0);
    Serial.printf("[yoto] refresh failed: %d %s\n", code, resp.c_str());
    return authRejected ? RefreshResult::AuthRejected : RefreshResult::OtherError;
}

static bool refreshTokenUnlocked() {
    if (s_refreshToken.length() == 0) return false;

    // Retry transient failures. Auth0 honours a small reuse-leeway window after
    // a rotation, so an immediate retry with the same token often succeeds even
    // if the previous response was lost in flight.
    const int kMaxAttempts = 3;
    for (int attempt = 1; attempt <= kMaxAttempts; attempt++) {
        RefreshResult r = refreshAttempt();
        if (r == RefreshResult::Success) return true;
        if (r == RefreshResult::AuthRejected) {
            Serial.println("[yoto] refresh token rejected; clearing stored auth");
            clearTokensUnlocked();
            return false;
        }
        // NetworkError / OtherError: transient — back off and retry.
        if (attempt < kMaxAttempts) {
            Serial.printf("[yoto] refresh transient failure, retry %d/%d\n",
                          attempt + 1, kMaxAttempts);
            vTaskDelay(pdMS_TO_TICKS(1000UL * attempt));
        }
    }
    // Exhausted retries on a transient error: keep the token so a later attempt
    // or a reboot can recover. Never clear here.
    Serial.println("[yoto] refresh failed after retries; keeping token for later");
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
    // synced yet we rely on the 401/403 retry path in apiGet/apiPost rather than
    // rotating the refresh token on every boot.
    bool needRefresh = s_accessToken.length() == 0;
    if (!needRefresh && clockValid() && s_tokenExpiresAt != 0 &&
        (unsigned long)nowEpoch() >= s_tokenExpiresAt) {
        needRefresh = true;
    }
    if (needRefresh) ok = refreshTokenUnlocked();
    unlockAuth();
    return ok;
}

String yotoGetAccessToken() {
    return accessTokenSnapshot();
}

// ---------- API helpers ----------

static String apiGet(const String &path) {
    if (!yotoEnsureToken()) return "";

    Serial.printf("[yoto] apiGet %s heap=%u internal=%u\n", path.c_str(),
        (unsigned)ESP.getFreeHeap(),
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    WiFiClientSecure sec;
    sec.setInsecure();
    HTTPClient http;
    http.begin(sec, String(API_BASE) + path);
    http.addHeader("Authorization", "Bearer " + accessTokenSnapshot());
    http.setTimeout(15000);

    int code = http.GET();
    String body = (code > 0) ? http.getString() : "";
    http.end();

    if (code == 401 || code == 403) {
        // Token might be stale, try refresh once. Yoto sometimes reports an
        // expired/invalid bearer as 403 instead of 401.
        if (forceRefreshToken()) {
            http.begin(sec, String(API_BASE) + path);
            http.addHeader("Authorization", "Bearer " + accessTokenSnapshot());
            http.setTimeout(15000);
            code = http.GET();
            body = (code > 0) ? http.getString() : "";
            http.end();
        }
    }
    if (code != 200) {
        Serial.printf("[yoto] GET %s -> %d\n", path.c_str(), code);
        return "";
    }
    return body;
}

static bool apiPost(const String &path, const String &jsonBody = "{}") {
    if (!yotoEnsureToken()) return false;

    Serial.printf("[yoto] apiPost %s heap=%u\n", path.c_str(), (unsigned)ESP.getFreeHeap());
    WiFiClientSecure sec;
    sec.setInsecure();
    HTTPClient http;
    http.begin(sec, String(API_BASE) + path);
    http.addHeader("Authorization", "Bearer " + accessTokenSnapshot());
    http.addHeader("Content-Type", "application/json");
    http.setTimeout(10000);

    int code = http.POST(jsonBody);
    http.end();

    if (code == 401 || code == 403) {
        if (forceRefreshToken()) {
            http.begin(sec, String(API_BASE) + path);
            http.addHeader("Authorization", "Bearer " + accessTokenSnapshot());
            http.addHeader("Content-Type", "application/json");
            http.setTimeout(10000);
            code = http.POST(jsonBody);
            http.end();
        }
    }

    if (code < 200 || code >= 300) {
        Serial.printf("[yoto] POST %s -> %d\n", path.c_str(), code);
        return false;
    }
    return true;
}

// ---------- Devices ----------

bool yotoListDevices(std::vector<YotoDevice> &out) {
    String body = apiGet("/device-v2/devices/mine");
    if (!body.length()) return false;

    JsonDocument doc(&s_jsonAllocator);
    if (deserializeJson(doc, body) != DeserializationError::Ok) return false;

    JsonArray devices = doc["devices"].as<JsonArray>();
    out.clear();
    for (JsonObject d : devices) {
        YotoDevice dev;
        dev.deviceId = d["deviceId"].as<String>();
        dev.name = d["name"] | "Player";
        dev.online = d["online"] | false;
        out.push_back(dev);
    }
    return true;
}

String yotoGetDeviceId() {
    lockAuth();
    String cachedDeviceId = s_deviceId;
    unlockAuth();
    if (cachedDeviceId.length()) return cachedDeviceId;
    std::vector<YotoDevice> devs;
    if (!yotoListDevices(devs) || devs.empty()) return "";
    String selectedDeviceId = devs[0].deviceId;
    lockAuth();
    s_deviceId = selectedDeviceId;
    saveTokens();
    unlockAuth();
    Serial.printf("[yoto] auto-selected device: %s (%s)\n",
                  selectedDeviceId.c_str(), devs[0].name.c_str());
    return selectedDeviceId;
}

// ---------- Library ----------

class PsramWriteStream : public Stream {
  public:
    ~PsramWriteStream() override {
        if (_buf) heap_caps_free(_buf);
    }

    bool reserve(size_t wanted) {
        if (wanted <= _cap) return true;
        size_t newCap = _cap ? _cap : 4096;
        while (newCap < wanted) newCap *= 2;
        uint8_t *next = (uint8_t *)heap_caps_realloc(
            _buf, newCap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!next) {
            setWriteError();
            return false;
        }
        _buf = next;
        _cap = newCap;
        return true;
    }

    size_t write(uint8_t b) override {
        return write(&b, 1);
    }

    size_t write(const uint8_t *data, size_t len) override {
        if (!len) return 0;
        if (!reserve(_len + len + 1)) return 0;
        memcpy(_buf + _len, data, len);
        _len += len;
        _buf[_len] = 0;
        return len;
    }

    int available() override { return 0; }
    int read() override { return -1; }
    int peek() override { return -1; }
    void flush() override {}

    void reset() {
        _len = 0;
        if (_buf) _buf[0] = 0;
        clearWriteError();
    }

    const char *data() const { return (const char *)_buf; }
    size_t size() const { return _len; }

  private:
    uint8_t *_buf = nullptr;
    size_t _len = 0;
    size_t _cap = 0;
};

static bool fetchLibraryPath(const char *path, PsramWriteStream &body) {
    body.reset();
    if (!yotoEnsureToken()) return false;

    WiFiClientSecure sec;
    sec.setInsecure();
    HTTPClient http;
    http.begin(sec, String(API_BASE) + path);
    http.addHeader("Authorization", "Bearer " + accessTokenSnapshot());
    http.setTimeout(30000);

    int code = http.GET();
    if (code == 401 || code == 403) {
        Serial.printf("[yoto] library GET %s -> %d, refreshing token\n", path, code);
        http.end();
        if (!forceRefreshToken()) return false;
        http.begin(sec, String(API_BASE) + path);
        http.addHeader("Authorization", "Bearer " + accessTokenSnapshot());
        http.setTimeout(30000);
        code = http.GET();
    }
    if (code != 200) {
        Serial.printf("[yoto] library GET %s -> %d\n", path, code);
        http.end();
        return false;
    }

    int expected = http.getSize();
    if (expected > 0) body.reserve((size_t)expected + 1);
    int written = http.writeToStream(&body);
    http.end();
    if (written < 0 || body.size() == 0) {
        Serial.printf("[yoto] library read failed: %d size=%u\n",
                      written, (unsigned)body.size());
        return false;
    }
    s_lastLibraryBodyBytes = body.size();
    Serial.printf("[yoto] library %s body: %u bytes\n", path, (unsigned)body.size());
    return true;
}

static String jsonString(JsonVariant v) {
    if (v.isNull()) return "";
    if (v.is<const char *>()) return String(v.as<const char *>());
    if (v.is<String>()) return v.as<String>();
    if (v.is<int>()) return String(v.as<int>());
    return "";
}

static String jsonStringConst(JsonVariantConst v) {
    if (v.isNull()) return "";
    if (v.is<const char *>()) return String(v.as<const char *>());
    if (v.is<String>()) return v.as<String>();
    if (v.is<int>()) return String(v.as<int>());
    return "";
}

static int jsonPercent(JsonVariantConst v, int fallback = -1) {
    String raw = jsonStringConst(v);
    raw.trim();
    if (!raw.length()) return fallback;
    bool numeric = true;
    for (unsigned i = 0; i < raw.length(); i++) {
        char c = raw[i];
        if (!isDigit(c) && !(i == 0 && c == '-')) {
            numeric = false;
            break;
        }
    }
    if (!numeric) return fallback;
    int val = raw.toInt();
    if (val < 0) return fallback;
    return max(0, min(100, val));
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

static String fnv1aHex(const char *data, size_t len) {
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < len; i++) {
        h ^= (uint8_t)data[i];
        h *= 16777619u;
    }
    char buf[12];
    snprintf(buf, sizeof(buf), "%08lx", (unsigned long)h);
    return String(buf);
}

static String firstString(JsonObject a, JsonObject b, const char *k1, const char *k2 = nullptr, const char *k3 = nullptr) {
    const char *keys[3] = { k1, k2, k3 };
    for (int i = 0; i < 3; i++) {
        if (!keys[i]) continue;
        String v = jsonString(a[keys[i]]);
        if (v.length()) return v;
        v = jsonString(b[keys[i]]);
        if (v.length()) return v;
    }
    return "";
}

static int firstInt(JsonObject a, JsonObject b, const char *k1, const char *k2 = nullptr) {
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

static String findStringRecursive(JsonVariantConst v, const char *k1, const char *k2 = nullptr, const char *k3 = nullptr) {
    if (v.is<JsonObjectConst>()) {
        JsonObjectConst obj = v.as<JsonObjectConst>();
        for (JsonPairConst kv : obj) {
            if (keyIs(kv.key().c_str(), k1, k2, k3)) {
                String val = jsonStringConst(kv.value());
                if (val.length()) return val;
            }
        }
        for (JsonPairConst kv : obj) {
            String val = findStringRecursive(kv.value(), k1, k2, k3);
            if (val.length()) return val;
        }
    } else if (v.is<JsonArrayConst>()) {
        for (JsonVariantConst item : v.as<JsonArrayConst>()) {
            String val = findStringRecursive(item, k1, k2, k3);
            if (val.length()) return val;
        }
    }
    return "";
}

static int findIntRecursive(JsonVariantConst v, const char *k1, const char *k2 = nullptr, const char *k3 = nullptr) {
    if (v.is<JsonObjectConst>()) {
        JsonObjectConst obj = v.as<JsonObjectConst>();
        for (JsonPairConst kv : obj) {
            if (keyIs(kv.key().c_str(), k1, k2, k3) && kv.value().is<int>()) return kv.value().as<int>();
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

static JsonObject nestedObject(JsonObject outer, const char *name) {
    JsonObject obj = outer[name].as<JsonObject>();
    return obj;
}

static String coverUrlFrom(JsonObject card, JsonObject meta) {
    JsonObject cover = nestedObject(meta, "cover");
    String url = firstString(cover, card, "imageS", "imageL", "image");
    if (url.length()) return url;
    url = firstString(cover, card, "imageUrl", "coverUrl", "coverImage");
    if (url.length()) return url;
    JsonObject cardCover = nestedObject(card, "cover");
    url = firstString(cardCover, meta, "imageS", "imageL", "image");
    if (url.length()) return url;
    JsonObject content = nestedObject(card, "content");
    JsonObject contentCover = nestedObject(content, "cover");
    return firstString(contentCover, content, "imageS", "imageL", "image");
}

static JsonObject cardContentObject(JsonObject outer) {
    JsonObject card = outer["card"].as<JsonObject>();
    if (!card.isNull()) return card;
    JsonObject content = outer["content"].as<JsonObject>();
    if (!content.isNull()) return content;
    return outer;
}

static String languageFrom(JsonObject meta, JsonObject card) {
    String lang = firstString(meta, card, "language", "locale");
    if (lang.length()) return lang;
    JsonArray langs = meta["languages"].as<JsonArray>();
    if (!langs.isNull() && langs.size() > 0) return jsonString(langs[0]);
    return "";
}

static void parseSeries(JsonObject meta, YotoCard &yc) {
    const char *note = meta["note"] | "";
    String noteStr(note);
    int hashPos = noteStr.lastIndexOf('#');
    if (hashPos > 0) {
        yc.series = noteStr.substring(0, hashPos);
        yc.series.trim();
        yc.sequenceNumber = noteStr.substring(hashPos + 1).toInt();
    } else {
        yc.series = meta["series"] | "";
        yc.sequenceNumber = meta["sequence_number"] | -1;
    }
}

static String playbackTypeFrom(JsonObject outer, JsonObject card, JsonObject meta) {
    JsonObject content = nestedObject(card, "content");
    JsonObject contentMeta = nestedObject(content, "metadata");
    String type = firstString(outer, card, "playbackType", "contentType");
    if (type.length()) return type;
    type = firstString(content, contentMeta, "playbackType", "contentType");
    if (type.length()) return type;
    type = firstString(meta, outer, "playbackType", "contentType");
    if (type.length()) return type;
    type = firstString(content, contentMeta, "type");
    if (type.length()) return type;
    type = firstString(meta, card, "type");
    if (type.length()) return type;
    return jsonString(outer["type"]);
}

static bool spanContains(const char *start, size_t len, const String &needle) {
    if (!start || !needle.length() || len < needle.length()) return false;
    const char first = needle[0];
    const size_t n = needle.length();
    for (size_t i = 0; i + n <= len; i++) {
        if (start[i] == first && memcmp(start + i, needle.c_str(), n) == 0) return true;
    }
    return false;
}

static bool extractLibraryCardObject(const char *json, size_t len, const String &cardId, String &out) {
    if (!json || !len || !cardId.length()) return false;

    const char *cardsKey = strstr(json, "\"cards\"");
    if (!cardsKey) return false;
    const char *array = strchr(cardsKey, '[');
    if (!array) return false;

    bool inString = false;
    bool escape = false;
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
                if (spanContains(objStart, objLen, cardId)) {
                    out = "";
                    out.reserve(objLen + 1);
                    out.concat(objStart, objLen);
                    return true;
                }
                objStart = nullptr;
            }
        }
    }
    return false;
}

static String cardIdFromDetailJson(const String &cardJson) {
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
    if (deserializeJson(doc, cardJson, DeserializationOption::Filter(filter)) != DeserializationError::Ok) return "";
    JsonObject outer = doc.as<JsonObject>();
    JsonObject card = cardContentObject(outer);
    String id = firstString(outer, card, "cardId", "contentId", "id");
    if (id.length()) return id;
    JsonObject nestedCard = outer["card"].as<JsonObject>();
    if (!nestedCard.isNull()) {
        JsonObject nestedContent = nestedCard["content"].as<JsonObject>();
        id = firstString(nestedCard, nestedContent, "cardId", "contentId", "id");
    }
    return id;
}

static void cacheLibraryDetailSidecars(const char *json, size_t len) {
    if (!sdcache::ready() || !json || !len) return;

    const char *cardsKey = strstr(json, "\"cards\"");
    if (!cardsKey) return;
    const char *array = strchr(cardsKey, '[');
    if (!array) return;

    bool inString = false;
    bool escape = false;
    int depth = 0;
    const char *objStart = nullptr;
    unsigned saved = 0;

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
                String cardJson;
                cardJson.reserve(objLen + 1);
                cardJson.concat(objStart, objLen);
                String id = cardIdFromDetailJson(cardJson);
                if (id.length() && sdcache::saveDetailJson(id, cardJson.c_str(), cardJson.length())) saved++;
                objStart = nullptr;
                vTaskDelay(1);
            }
        }
    }
    if (saved) Serial.printf("[yoto] cached %u card detail sidecars\n", saved);
}

static void fillDetailFromObjects(JsonObject card, JsonObject meta, JsonObject content, YotoCardDetail &out) {
    if (!meta.isNull()) {
        if (!out.description.length()) out.description = firstString(meta, card, "description", "shortDescription", "summary");
        if (!out.author.length()) out.author = firstString(meta, card, "author", "artist");
        if (!out.narrator.length()) out.narrator = firstString(meta, card, "narrator", "readBy");
        if (!out.genre.length()) out.genre = firstString(meta, card, "genre", "category");
        if (!out.language.length()) out.language = languageFrom(meta, card);
        if (out.duration <= 0) {
            JsonObject media = meta["media"].as<JsonObject>();
            out.duration = firstInt(meta, media, "duration", "durationSeconds");
        }
        if (!out.series.length()) {
            YotoCard tmp;
            tmp.sequenceNumber = -1;
            parseSeries(meta, tmp);
            out.series = tmp.series;
            out.sequenceNumber = tmp.sequenceNumber;
        }
    }

    if (!content.isNull()) {
        JsonObject contentMeta = content["metadata"].as<JsonObject>();
        fillDetailFromObjects(content, contentMeta, JsonObject(), out);
    }
}

static bool parseCardDetailJson(const String &cardJson, YotoCardDetail &out);

static bool yotoFetchFamilyLibraryCardDetail(const String &cardId, YotoCardDetail &out) {
    String cachedJson;
    if (sdcache::loadDetailJson(cardId, cachedJson)) {
        Serial.printf("[yoto] detail %s from SD sidecar (%u bytes)\n", cardId.c_str(), (unsigned)cachedJson.length());
        return parseCardDetailJson(cachedJson, out);
    }

    PsramWriteStream body;
    if (!fetchLibraryPath("/card/family/library", body)) return false;

    String cardJson;
    if (!extractLibraryCardObject(body.data(), body.size(), cardId, cardJson)) {
        Serial.printf("[yoto] family detail card not found: %s\n", cardId.c_str());
        return false;
    }

    sdcache::saveDetailJson(cardId, cardJson.c_str(), cardJson.length());

    return parseCardDetailJson(cardJson, out);
}

static bool parseCardDetailJson(const String &cardJson, YotoCardDetail &out) {
    size_t jsonFreeBefore = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    JsonDocument doc(&s_jsonAllocator);
    DeserializationError err = deserializeJson(doc, cardJson);
    size_t jsonFreeAfter = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    s_lastDetailJsonBytes = jsonFreeBefore > jsonFreeAfter ? jsonFreeBefore - jsonFreeAfter : 0;
    if (err != DeserializationError::Ok) {
        Serial.printf("[yoto] detail parse error: %s\n", err.c_str());
        return false;
    }

    JsonObject outer = doc.as<JsonObject>();
    JsonObject card = cardContentObject(outer);
    fillDetailFromObjects(card, card["metadata"].as<JsonObject>(), card["content"].as<JsonObject>(), out);
    fillDetailFromObjects(outer, outer["metadata"].as<JsonObject>(), outer["content"].as<JsonObject>(), out);

    JsonObject nestedCard = outer["card"].as<JsonObject>();
    if (!nestedCard.isNull()) {
        fillDetailFromObjects(nestedCard, nestedCard["metadata"].as<JsonObject>(), nestedCard["content"].as<JsonObject>(), out);
    }

    JsonVariantConst root = doc.as<JsonVariantConst>();
    if (!out.description.length()) out.description = findStringRecursive(root, "description", "shortDescription", "summary");
    if (!out.author.length()) out.author = findStringRecursive(root, "author", "artist");
    if (!out.narrator.length()) out.narrator = findStringRecursive(root, "narrator", "readBy");
    if (!out.genre.length()) out.genre = findStringRecursive(root, "genre", "category");
    if (!out.language.length()) out.language = findStringRecursive(root, "language", "locale");
    if (!out.series.length()) out.series = findStringRecursive(root, "series");
    if (out.sequenceNumber <= 0) out.sequenceNumber = findIntRecursive(root, "sequence_number", "sequenceNumber");
    if (out.duration <= 0) out.duration = findIntRecursive(root, "duration", "durationSeconds");

    Serial.printf("[yoto] detail parsed desc=%u author=%u series=%u duration=%d\n",
        (unsigned)out.description.length(), (unsigned)out.author.length(),
        (unsigned)out.series.length(), out.duration);
    return out.description.length() || out.author.length() || out.genre.length() || out.series.length() || out.duration > 0;
}

static void resetCardDetail(YotoCardDetail &out) {
    out.description = "";
    out.chapterCount = 0;
    out.trackCount = 0;
    out.narrator = "";
    out.genre = "";
    out.author = "";
    out.series = "";
    out.language = "";
    out.sequenceNumber = -1;
    out.duration = 0;
}

static bool parseLibraryCard(JsonObject outer, YotoCard &yc) {
    JsonObject card = cardContentObject(outer);
    JsonObject meta = card["metadata"].as<JsonObject>();
    JsonObject media = meta["media"].as<JsonObject>();

    yc.shareType = outer["shareType"] | "";
    yc.cardId = firstString(outer, card, "cardId", "contentId", "id");
    if (!yc.cardId.length()) return false;

    yc.title = firstString(outer, card, "title", "name");
    if (!yc.title.length()) yc.title = meta["title"] | "Untitled";
    yc.author = firstString(meta, card, "author", "artist");
    yc.coverUrl = coverUrlFrom(card, meta);
    yc.description = "";
    yc.category = "";
    yc.language = "";
    yc.playbackType = playbackTypeFrom(outer, card, meta);
    yc.playbackType.toLowerCase();
    yc.duration = firstInt(meta, media, "duration", "durationSeconds");
    yc.sequenceNumber = -1;
    parseSeries(meta, yc);

    JsonVariantConst root = outer;
    yc.addedAt = findStringRecursive(root, "createdAt", "created_at", "addedAt");
    if (!yc.addedAt.length()) yc.addedAt = findStringRecursive(root, "added_at", "dateCreated", "date_created");
    yc.lastPlayedAt = findStringRecursive(root, "lastPlayedAt", "last_played_at", "playedAt");
    if (!yc.lastPlayedAt.length()) yc.lastPlayedAt = findStringRecursive(root, "lastPlayed", "lastPlayedDate", "last_played");
    return true;
}

static bool parseLibraryCardsStreaming(const char *json, size_t len, YotoCardList &out) {
    if (!json || !len) return false;

    const char *cardsKey = strstr(json, "\"cards\"");
    if (!cardsKey) return false;
    const char *array = strchr(cardsKey, '[');
    if (!array) return false;

    JsonDocument filter(&s_jsonAllocator);
    allowLibraryCardFields(filter);

    out.clear();
    out.reserve(384);
    size_t maxCardJsonBytes = 0;
    bool inString = false;
    bool escape = false;
    int depth = 0;
    const char *objStart = nullptr;
    unsigned parsed = 0;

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
                size_t jsonFreeBefore = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
                {
                    JsonDocument doc(&s_jsonAllocator);
                    DeserializationError err = deserializeJson(
                        doc, objStart, objLen, DeserializationOption::Filter(filter));
                    size_t jsonFreeAfter = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
                    size_t used = jsonFreeBefore > jsonFreeAfter ? jsonFreeBefore - jsonFreeAfter : 0;
                    if (used > maxCardJsonBytes) maxCardJsonBytes = used;

                    if (err == DeserializationError::Ok) {
                        YotoCard yc;
                        if (parseLibraryCard(doc.as<JsonObject>(), yc)) {
                            out.push_back(std::move(yc));
                            parsed++;
                        }
                    } else {
                        Serial.printf("[yoto] card parse error at %u: %s\n", parsed, err.c_str());
                    }
                }
                objStart = nullptr;
                vTaskDelay(1);
            }
        }
    }

    s_lastLibraryJsonBytes = maxCardJsonBytes;
    Serial.printf("[yoto] library streamed parse: %u cards peakJson=%uK\n",
        parsed, (unsigned)((maxCardJsonBytes + 1023) / 1024));
    return parsed > 0;
}

bool yotoFetchLibrary(YotoCardList &out) {
    if (!yotoEnsureToken()) return false;

    Serial.printf("[yoto] fetch library, heap=%u internal=%u psram=%u\n",
        (unsigned)ESP.getFreeHeap(),
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
        (unsigned)ESP.getFreePsram());

    PsramWriteStream body;
    const char *source = "/card/family/library";
    if (!fetchLibraryPath(source, body)) {
        source = "/content/mine?showdeleted=false";
        if (!fetchLibraryPath(source, body)) return false;
    }

    if (strcmp(source, "/card/family/library") == 0) {
        String nextSig = fnv1aHex(body.data(), body.size());
        String prevSig;
        if (sdcache::loadDetailsSignature(prevSig) && prevSig == nextSig) {
            Serial.printf("[yoto] detail sidecars unchanged (%s)\n", nextSig.c_str());
        } else {
            cacheLibraryDetailSidecars(body.data(), body.size());
            sdcache::saveDetailsSignature(nextSig);
        }
    }

    if (!parseLibraryCardsStreaming(body.data(), body.size(), out)) {
        Serial.println("[yoto] library parse error: no cards parsed");
        return false;
    }

    Serial.printf("[yoto] library %s: %u cards\n", source, (unsigned)out.size());
    return true;
}

// ---------- Card detail ----------

bool yotoFetchCardDetail(const String &cardId, YotoCardDetail &out) {
    resetCardDetail(out);

    String cachedJson;
    if (sdcache::loadDetailJson(cardId, cachedJson)) {
        Serial.printf("[yoto] detail %s from SD sidecar (%u bytes)\n", cardId.c_str(), (unsigned)cachedJson.length());
        return parseCardDetailJson(cachedJson, out);
    }

    String body = apiGet("/content/" + cardId);
    if (!body.length()) return yotoFetchFamilyLibraryCardDetail(cardId, out);

    size_t jsonFreeBefore = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    JsonDocument doc(&s_jsonAllocator);
    if (deserializeJson(doc, body) != DeserializationError::Ok) {
        return yotoFetchFamilyLibraryCardDetail(cardId, out);
    }
    size_t jsonFreeAfter = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    s_lastDetailJsonBytes = jsonFreeBefore > jsonFreeAfter ? jsonFreeBefore - jsonFreeAfter : 0;

    // API sometimes wraps as {"card": {...}}
    JsonObject card = doc["card"].as<JsonObject>();
    if (card.isNull()) card = doc.as<JsonObject>();

    JsonObject meta = card["metadata"].as<JsonObject>();
    JsonObject content = card["content"].as<JsonObject>();

    if (!meta.isNull()) {
        out.description = meta["description"] | "";
        out.narrator = meta["narrator"] | (meta["readBy"] | "");
        out.genre = meta["genre"] | "";
        out.author = meta["author"] | "";
        out.series = meta["series"] | "";
        out.language = meta["language"] | "";
        out.sequenceNumber = meta["sequence_number"] | -1;
        out.duration = meta["duration"] | 0;

        // Series from metadata.note fallback (same as library fetch)
        if (out.series.length() == 0) {
            const char *note = meta["note"] | "";
            String noteStr(note);
            int hashPos = noteStr.lastIndexOf('#');
            if (hashPos > 0) {
                out.series = noteStr.substring(0, hashPos);
                out.series.trim();
                out.sequenceNumber = noteStr.substring(hashPos + 1).toInt();
            }
        }
    }

    if (!content.isNull()) {
        JsonArray chapters = content["chapters"].as<JsonArray>();
        out.chapterCount = chapters.size();
        for (JsonObject ch : chapters) {
            JsonArray tracks = ch["tracks"].as<JsonArray>();
            out.trackCount += tracks.size();
        }
    }

    if (!out.description.length()) {
        yotoFetchFamilyLibraryCardDetail(cardId, out);
    }
    return true;
}

// ---------- Player control ----------

bool yotoPlayCard(const String &cardId) {
    String did = yotoGetDeviceId();
    if (!did.length()) return false;
    String payload = "{\"uri\":\"https://yoto.io/" + cardId + "\"}";
    return apiPost("/device-v2/" + did + "/command/card/start", payload);
}

bool yotoPause() {
    String did = yotoGetDeviceId();
    if (!did.length()) return false;
    return apiPost("/device-v2/" + did + "/command/card/pause");
}

bool yotoResume() {
    String did = yotoGetDeviceId();
    if (!did.length()) return false;
    return apiPost("/device-v2/" + did + "/command/card/resume");
}

bool yotoStop() {
    String did = yotoGetDeviceId();
    if (!did.length()) return false;
    return apiPost("/device-v2/" + did + "/command/card/stop");
}

static int s_cachedMaxVolumeLimit = 100;
static bool s_cachedMaxVolumeKnown = false;
static unsigned long s_volumeLimitFetchedAt = 0;
static const unsigned long VOLUME_LIMIT_TTL_MS = 5UL * 60UL * 1000UL;

bool yotoFetchVolumeState(YotoVolumeState &out) {
    out = YotoVolumeState();
    if (!DEVICE_LIMIT_SCOPES_ENABLED) {
        static bool logged = false;
        if (!logged) {
            Serial.println("[yoto] volume limit probe disabled: device status/config scopes not requested");
            logged = true;
        }
        return false;
    }

    String did = yotoGetDeviceId();
    if (!did.length()) return false;

    int dayLimit = -1;
    int nightLimit = -1;
    int currentVolume = -1;
    int dayMode = -1;
    bool gotAny = false;

    String configBody = apiGet("/device-v2/" + did + "/config");
    if (configBody.length()) {
        JsonDocument doc(&s_jsonAllocator);
        if (deserializeJson(doc, configBody) == DeserializationError::Ok) {
            JsonObject config = doc["config"].as<JsonObject>();
            if (!config.isNull()) {
                dayLimit = jsonPercent(config["maxVolumeLimit"], -1);
                nightLimit = jsonPercent(config["nightMaxVolumeLimit"], -1);
                currentVolume = jsonPercent(config["volumeLevel"], currentVolume);
                gotAny = dayLimit >= 0 || nightLimit >= 0 || currentVolume >= 0;
            }
        }
    }

    String statusBody = apiGet("/device-v2/" + did + "/status");
    if (statusBody.length()) {
        JsonDocument doc(&s_jsonAllocator);
        if (deserializeJson(doc, statusBody) == DeserializationError::Ok) {
            JsonObject status = doc.as<JsonObject>();
            dayMode = jsonPercent(status["dayMode"], -1);
            currentVolume = jsonPercent(status["userVolumePercentage"], currentVolume);
            currentVolume = jsonPercent(status["systemVolumePercentage"], currentVolume);
            gotAny = true;
        }
    }

    int selectedLimit = -1;
    if (dayMode == 0 && nightLimit >= 0) selectedLimit = nightLimit;
    else if (dayLimit >= 0) selectedLimit = dayLimit;
    else if (nightLimit >= 0) selectedLimit = nightLimit;

    if (selectedLimit >= 0) {
        out.maxVolumeLimit = selectedLimit;
        out.maxKnown = true;
        s_cachedMaxVolumeLimit = selectedLimit;
        s_cachedMaxVolumeKnown = true;
        s_volumeLimitFetchedAt = millis();
    }
    out.currentVolume = currentVolume;

    Serial.printf("[yoto] volume state current=%d max=%d known=%d dayMode=%d\n",
        out.currentVolume, out.maxVolumeLimit, out.maxKnown, dayMode);
    return gotAny;
}

bool yotoSetVolume(int vol) {
    String did = yotoGetDeviceId();
    if (!did.length()) return false;
    if (!s_cachedMaxVolumeKnown || millis() - s_volumeLimitFetchedAt > VOLUME_LIMIT_TTL_MS) {
        YotoVolumeState state;
        yotoFetchVolumeState(state);
    }
    int limit = s_cachedMaxVolumeKnown ? s_cachedMaxVolumeLimit : 100;
    vol = max(0, min(limit, vol));
    Serial.printf("[yoto] set volume %d (limit=%d known=%d)\n", vol, limit, s_cachedMaxVolumeKnown);
    String payload = "{\"volume\":" + String(vol) + "}";
    return apiPost("/device-v2/" + did + "/command/volume/set", payload);
}

// ---------- Cover download + PNG decode ----------

// Dedicated buffers for net task to avoid heap thrashing/overlap with cover cache.
static uint8_t *s_rawBuf = nullptr;
static const size_t kRawBufSize = 256 * 1024; // exact 144px CDN thumbnails are typically < 25 KB

static void ensureNetBuffers() {
    if (!s_rawBuf) s_rawBuf = (uint8_t *)heap_caps_malloc(kRawBufSize, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

struct PngleCoverDecode {
    uint8_t *rgb565 = nullptr;
    int thumbSize = 144;
    uint32_t pngW = 0;
    uint32_t pngH = 0;
    int outW = 0;
    int outH = 0;
    int offX = 0;
    int offY = 0;
    uint8_t alphaMin = 255;
    uint8_t alphaMax = 0;
    uint32_t transparentPixels = 0;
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

    if ((uint64_t)w * sz > (uint64_t)h * sz) {
        ctx->outH = max(1, (int)((uint64_t)h * sz / w));
    } else {
        ctx->outW = max(1, (int)((uint64_t)w * sz / h));
    }
    ctx->offX = (sz - ctx->outW) / 2;
    ctx->offY = (sz - ctx->outH) / 2;
    memset(ctx->rgb565, 0xFF, (size_t)sz * sz * 2);
    ctx->initialized = true;
    if (ctx->outW != sz || ctx->outH != sz) {
        Serial.printf("[yoto] cover letterbox %ux%u -> %dx%d at %d,%d\n",
            (unsigned)w, (unsigned)h, ctx->outW, ctx->outH, ctx->offX, ctx->offY);
    }
}

static void pngleCoverDraw(pngle_t *pngle, uint32_t x, uint32_t y, uint32_t w, uint32_t h, const uint8_t rgba[4]) {
    PngleCoverDecode *ctx = (PngleCoverDecode *)pngle_get_user_data(pngle);
    if (!ctx || !ctx->initialized || !ctx->rgb565 || ctx->pngW == 0 || ctx->pngH == 0) return;

    uint8_t r = rgba[0];
    uint8_t g = rgba[1];
    uint8_t b = rgba[2];
    uint8_t a = rgba[3];
    if (a < ctx->alphaMin) ctx->alphaMin = a;
    if (a > ctx->alphaMax) ctx->alphaMax = a;
    if (a < 255) ctx->transparentPixels += w * h;
    if (a < 255) {
        r = (uint8_t)((r * a + 255 * (255 - a)) / 255);
        g = (uint8_t)((g * a + 255 * (255 - a)) / 255);
        b = (uint8_t)((b * a + 255 * (255 - a)) / 255);
    }
    const uint16_t rgb565Pixel = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);

    int dx0 = ctx->offX + (int)((uint64_t)x * ctx->outW / ctx->pngW);
    int dy0 = ctx->offY + (int)((uint64_t)y * ctx->outH / ctx->pngH);
    int dx1 = ctx->offX + (int)(((uint64_t)(x + w) * ctx->outW + ctx->pngW - 1) / ctx->pngW);
    int dy1 = ctx->offY + (int)(((uint64_t)(y + h) * ctx->outH + ctx->pngH - 1) / ctx->pngH);

    const int sz = ctx->thumbSize;
    dx0 = max(0, min(sz, dx0));
    dy0 = max(0, min(sz, dy0));
    dx1 = max(0, min(sz, dx1));
    dy1 = max(0, min(sz, dy1));
    if (dx1 <= dx0 || dy1 <= dy0) return;

    for (int yy = dy0; yy < dy1; yy++) {
        uint8_t *row = ctx->rgb565 + ((size_t)yy * sz + dx0) * 2;
        for (int xx = dx0; xx < dx1; xx++) {
            row[0] = rgb565Pixel & 0xFF;
            row[1] = (rgb565Pixel >> 8) & 0xFF;
            row += 2;
        }
    }
}

static void pngleCoverDone(pngle_t *pngle) {
    PngleCoverDecode *ctx = (PngleCoverDecode *)pngle_get_user_data(pngle);
    if (ctx) ctx->done = true;
}

static String appendImageResizeParams(const String &url, int width, int quality) {
    String base = url;
    String kept;
    int q = base.indexOf('?');
    if (q >= 0) {
        kept = base.substring(q + 1);
        base = base.substring(0, q);
    }

    String out = base;
    bool hasParams = false;
    int start = 0;
    while (start < kept.length()) {
        int amp = kept.indexOf('&', start);
        if (amp < 0) amp = kept.length();
        String param = kept.substring(start, amp);
        int eq = param.indexOf('=');
        String key = eq >= 0 ? param.substring(0, eq) : param;
        if (key != "width" && key != "height" && key != "quality") {
            out += hasParams ? '&' : '?';
            out += param;
            hasParams = true;
        }
        start = amp + 1;
    }

    out += hasParams ? '&' : '?';
    out += "width=" + String(width) + "&quality=" + String(quality);
    return out;
}

bool yotoDownloadCover(const String &url, uint8_t **outRgb565, int thumbSize) {
    if (outRgb565) *outRgb565 = nullptr;
    if (!url.length() || !outRgb565) return false;
    ensureNetBuffers();
    if (!s_rawBuf) return false;

    // Ask the CDN to scale by width only so tall book covers aren't cropped.
    const int sz = thumbSize > 0 ? thumbSize : 144;
    const int quality = sz > 144 ? 85 : 70;
    String resizedUrl = appendImageResizeParams(url, sz, quality);

    Serial.printf("[yoto] fetch cover: %s\n", resizedUrl.c_str());

    WiFiClientSecure sec;
    sec.setInsecure();
    HTTPClient http;
    http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
    http.begin(sec, resizedUrl);
    http.addHeader("Accept", "image/png,image/jpeg,*/*");
    http.setTimeout(15000);
    const char *hdrs[] = {"Content-Type", "Content-Length", "Server"};
    http.collectHeaders(hdrs, 3);
    int code = http.GET();
    if (code != 200) { Serial.printf("[yoto] cover HTTP %d\n", code); http.end(); return false; }

    int len = http.getSize();
    String ct = http.header("Content-Type");
    Serial.printf("[yoto] cover %d bytes ct=%s\n", len, ct.c_str());
    if (len <= 0 || len > (int)kRawBufSize) { http.end(); return false; }

    WiFiClient *stream = http.getStreamPtr();
    size_t got = 0;
    unsigned long t0 = millis();
    while (got < (size_t)len && (millis() - t0) < 20000) {
        int avail = stream->available();
        if (avail <= 0) { if (!stream->connected()) break; delay(10); continue; }
        int toRead = min(avail, (int)(len - got));
        int n = stream->read(s_rawBuf + got, toRead);
        if (n <= 0) break;
        got += n;
        delay(1);
    }
    http.end();

    if ((int)got != len) {
        Serial.printf("[yoto] cover short read: %u/%d\n", (unsigned)got, len);
        return false;
    }

    if (got >= 4 && s_rawBuf[0] == 0x89 && s_rawBuf[1] == 'P' && s_rawBuf[2] == 'N' && s_rawBuf[3] == 'G') {
        uint8_t *rgb565 = (uint8_t *)heap_caps_malloc((size_t)sz * sz * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!rgb565) {
            Serial.println("[yoto] RGB565 alloc failed");
            return false;
        }

        pngle_t *pngle = pngle_new();
        if (!pngle) {
            Serial.println("[yoto] pngle alloc failed");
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

        uint8_t feedBuf[1024];
        size_t remain = 0;
        size_t consumed = 0;
        while (consumed < got) {
            if (remain >= sizeof(feedBuf)) {
                Serial.println("[yoto] pngle feed buffer exceeded");
                pngle_destroy(pngle);
                heap_caps_free(rgb565);
                return false;
            }
            size_t toCopy = min(sizeof(feedBuf) - remain, got - consumed);
            memcpy(feedBuf + remain, s_rawBuf + consumed, toCopy);
            consumed += toCopy;

            int fed = pngle_feed(pngle, feedBuf, remain + toCopy);
            if (fed < 0) {
                Serial.printf("[yoto] pngle decode failed: %s\n", pngle_error(pngle));
                pngle_destroy(pngle);
                heap_caps_free(rgb565);
                return false;
            }
            remain = remain + toCopy - (size_t)fed;
            if (remain > 0) {
                if (remain >= sizeof(feedBuf)) {
                    Serial.println("[yoto] pngle feed buffer exceeded");
                    pngle_destroy(pngle);
                    heap_caps_free(rgb565);
                    return false;
                }
                memmove(feedBuf, feedBuf + fed, remain);
            }
            delay(1);
        }

        if (!ctx.initialized || !ctx.done) {
            Serial.printf("[yoto] pngle incomplete init=%d done=%d remain=%u\n",
                ctx.initialized, ctx.done, (unsigned)remain);
            pngle_destroy(pngle);
            heap_caps_free(rgb565);
            return false;
        }

        Serial.printf("[yoto] PNG %ux%u decoded OK with pngle to RGB565 %p\n",
            (unsigned)ctx.pngW, (unsigned)ctx.pngH, rgb565);
        if (ctx.transparentPixels) {
            Serial.printf("[yoto] PNG alpha min=%u max=%u transparent=%u/%u\n",
                ctx.alphaMin, ctx.alphaMax, (unsigned)ctx.transparentPixels,
                (unsigned)(ctx.pngW * ctx.pngH));
        }
        pngle_destroy(pngle);
        *outRgb565 = rgb565;
        return true;
    }

    Serial.printf("[yoto] cover: unknown format (0x%02X 0x%02X)\n", s_rawBuf[0], s_rawBuf[1]);
    return false;
}

YotoApiMemoryStats yotoApiMemoryStats() {
    YotoApiMemoryStats stats;
    stats.coverScratchBytes = s_rawBuf ? kRawBufSize : 0;
    stats.lastLibraryBodyBytes = s_lastLibraryBodyBytes;
    stats.lastLibraryJsonBytes = s_lastLibraryJsonBytes;
    stats.lastDetailJsonBytes = s_lastDetailJsonBytes;
    return stats;
}
