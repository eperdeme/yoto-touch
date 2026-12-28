// yoto_api.cpp — Direct Yoto cloud API client, ESP-IDF port.
// All functions are blocking; call from the net task only.
//
// Token-refresh state machine: only an explicit OAuth rejection clears stored
// tokens; network/5xx errors retry with backoff and KEEP the token (Yoto uses
// rotating refresh tokens — losing one to a transient error forces re-login).
#include "yoto_api.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <ctime>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"

#include <ArduinoJson.h>
#include <pngle.h>
#include "lvgl.h"
#if defined(LV_USE_TJPGD) && LV_USE_TJPGD
#include "src/libs/tjpgd/tjpgd.h"
#endif

#include "http_util.h"
#include "storage/sd_cache.h"
#include "app/config.h"
#include "app/device_config.h"
#include "app/psram.h"

static const char *TAG = "yoto";

static const char *AUTH_BASE     = "https://login.yotoplay.com";
static const char *API_BASE      = "https://api.yotoplay.com";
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

static size_t s_lastLibraryBodyBytes = 0;
static size_t s_lastDetailJsonBytes  = 0;

static bool contains(const PsramString &hay, const char *needle) {
    return hay.find(needle) != PsramString::npos;
}

// Replace common UTF-8 punctuation not present in LVGL's built-in ASCII Montserrat
// fonts (em/en dash, curly quotes, ellipsis, NBSP, Latin-1 accents) and trim whitespace.
static const char *foldLatin1(uint8_t c2) {
    switch (c2) {
    case 0x80: case 0x81: case 0x82: case 0x83: case 0x84: case 0x85: return "A";
    case 0x86: return "AE";
    case 0x87: return "C";
    case 0x88: case 0x89: case 0x8A: case 0x8B: return "E";
    case 0x8C: case 0x8D: case 0x8E: case 0x8F: return "I";
    case 0x90: return "D";
    case 0x91: return "N";
    case 0x92: case 0x93: case 0x94: case 0x95: case 0x96: case 0x98: return "O";
    case 0x99: case 0x9A: case 0x9B: case 0x9C: return "U";
    case 0x9D: return "Y";
    case 0x9F: return "ss";
    case 0xA0: case 0xA1: case 0xA2: case 0xA3: case 0xA4: case 0xA5: return "a";
    case 0xA6: return "ae";
    case 0xA7: return "c";
    case 0xA8: case 0xA9: case 0xAA: case 0xAB: return "e";
    case 0xAC: case 0xAD: case 0xAE: case 0xAF: return "i";
    case 0xB0: return "d";
    case 0xB1: return "n";
    case 0xB2: case 0xB3: case 0xB4: case 0xB5: case 0xB6: case 0xB8: return "o";
    case 0xB9: case 0xBA: case 0xBB: case 0xBC: return "u";
    case 0xBD: case 0xBF: return "y";
    default: return nullptr;
    }
}

static std::string sanitizeText(const std::string &in) {
    std::string out;
    out.reserve(in.size());
    for (size_t i = 0; i < in.size(); ) {
        uint8_t c = (uint8_t)in[i];
        if (c == 0xC2 && i + 1 < in.size()) {
            uint8_t c2 = (uint8_t)in[i + 1];
            if (c2 == 0xA0) { out += ' '; i += 2; continue; }
            if (c2 == 0xAB || c2 == 0xBB) { out += '"'; i += 2; continue; }
            out += in[i++];
        } else if (c == 0xC3 && i + 1 < in.size()) {
            const char *rep = foldLatin1((uint8_t)in[i + 1]);
            if (rep) { out += rep; i += 2; continue; }
            out += in[i++];
        } else if (c == 0xC5 && i + 1 < in.size()) {
            uint8_t c2 = (uint8_t)in[i + 1];
            if (c2 == 0x92) { out += "OE"; i += 2; continue; }
            if (c2 == 0x93) { out += "oe"; i += 2; continue; }
            out += in[i++];
        } else if (c == 0xE2 && i + 2 < in.size() && (uint8_t)in[i + 1] == 0x80) {
            uint8_t c2 = (uint8_t)in[i + 2];
            if (c2 == 0x93 || c2 == 0x94) { out += '-'; i += 3; continue; }
            if (c2 == 0x98 || c2 == 0x99) { out += '\''; i += 3; continue; }
            if (c2 == 0x9C || c2 == 0x9D) { out += '"'; i += 3; continue; }
            if (c2 == 0xA6)               { out += "..."; i += 3; continue; }
            out += in[i++];
        } else if (c == '\r' || c == '\n' || c == '\t') {
            out += ' ';
            i++;
        } else {
            out += in[i++];
        }
    }
    size_t start = out.find_first_not_of(' ');
    if (start == std::string::npos) return "";
    size_t end = out.find_last_not_of(' ');
    return out.substr(start, end - start + 1);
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

static int jsonPercent(JsonVariantConst v, int fallback) {
    if (v.isNull()) return fallback;
    if (v.is<int>()) return std::max(0, std::min(100, v.as<int>()));
    if (v.is<float>()) return std::max(0, std::min(100, (int)v.as<float>()));
    return fallback;
}

// ---------- token & device storage (NVS) ----------

static std::string s_accessToken;
static std::string s_refreshToken;
static uint32_t s_tokenExpiresAt = 0;   // absolute epoch seconds, 0 = unknown
static std::string s_deviceId;
static std::string s_deviceName;
static SemaphoreHandle_t s_authMtx = nullptr;

static void lockAuth()   { if (s_authMtx) xSemaphoreTake(s_authMtx, portMAX_DELAY); }
static void unlockAuth() { if (s_authMtx) xSemaphoreGive(s_authMtx); }

// SNTP is started after WiFi connects; time() is only trustworthy once synced.
static const time_t CLOCK_VALID_THRESHOLD = 1700000000;  // 2023-11-14
static time_t nowEpoch() { return time(nullptr); }
static bool clockValid() { return nowEpoch() > CLOCK_VALID_THRESHOLD; }

static uint64_t uptimeMs() {
    return (uint64_t)(esp_timer_get_time() / 1000ULL);
}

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
    nvs_set_str(h, "dev_name", s_deviceName.c_str());
    nvs_commit(h);
    nvs_close(h);
}

static void loadTokens() {
    nvs_handle_t h;
    if (nvs_open(kNvsNamespace, NVS_READONLY, &h) != ESP_OK) return;
    s_accessToken = nvsGetStr(h, "access");
    s_refreshToken = nvsGetStr(h, "refresh");
    if (nvs_get_u32(h, "expires", &s_tokenExpiresAt) != ESP_OK) s_tokenExpiresAt = 0;
    s_deviceId = nvsGetStr(h, "device");
    s_deviceName = nvsGetStr(h, "dev_name");
    nvs_close(h);
}

static void clearTokensUnlocked() {
    s_accessToken.clear();
    s_refreshToken.clear();
    s_tokenExpiresAt = 0;
    s_deviceId.clear();
    s_deviceName.clear();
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

static int s_cachedMaxVolumeLimit = 100;
static bool s_cachedMaxVolumeKnown = false;
static uint64_t s_volumeLimitFetchedMs = 0;
static const uint64_t kVolumeLimitTtlMs = 5ULL * 60ULL * 1000ULL;
static bool s_configEndpointSupported = true;
static bool s_statusEndpointSupported = true;
static bool s_authRevoked = false;

void yotoApiInit() {
    if (!s_authMtx) s_authMtx = xSemaphoreCreateMutex();
    lockAuth();
    s_accessToken.clear();
    s_refreshToken.clear();
    s_tokenExpiresAt = 0;
    s_deviceId.clear();
    s_deviceName.clear();
    s_cachedMaxVolumeLimit = 100;
    s_cachedMaxVolumeKnown = false;
    s_volumeLimitFetchedMs = 0;
    s_configEndpointSupported = true;
    s_statusEndpointSupported = true;
    s_authRevoked = false;
    loadTokens();
    unlockAuth();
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

bool yotoAuthRevoked() {
    lockAuth();
    bool revoked = s_authRevoked;
    unlockAuth();
    return revoked;
}

void yotoClearTokens() {
    lockAuth();
    s_authRevoked = false;
    clearTokensUnlocked();
    unlockAuth();
}

// ---------- Device Code Flow ----------

DeviceCodeResult yotoStartDeviceFlow() {
    DeviceCodeResult res;
    std::string clientId = device_config_client_id();
    if (clientId.empty()) {
        ESP_LOGW(TAG, "cannot start device flow: Yoto Client ID not configured");
        return res;
    }

    std::string body = "client_id=" + urlEncode(clientId) +
                       "&scope=" + urlEncode(SCOPES) +
                       "&audience=" + urlEncode(YOTO_AUDIENCE);
    HttpResponse resp = httpPost(std::string(AUTH_BASE) + "/oauth/device/code",
                                 body, "application/x-www-form-urlencoded");
    if (resp.status != 200) {
        ESP_LOGW(TAG, "device code request failed: %d", resp.status);
        return res;
    }

    JsonDocument doc(&s_jsonAllocator);
    if (deserializeJson(doc, resp.body.c_str(), resp.body.size()) != DeserializationError::Ok) {
        return res;
    }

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
    std::string clientId = device_config_client_id();
    if (clientId.empty()) return "error";
    std::string body = "grant_type=urn%3Aietf%3Aparams%3Aoauth%3Agrant-type%3Adevice_code"
                       "&device_code=" + urlEncode(deviceCode) +
                       "&client_id=" + urlEncode(clientId);
    HttpResponse resp = httpPost(std::string(AUTH_BASE) + "/oauth/token",
                                 body, "application/x-www-form-urlencoded");

    if (resp.status == 200) {
        JsonDocument doc(&s_jsonAllocator);
        if (deserializeJson(doc, resp.body.c_str(), resp.body.size()) != DeserializationError::Ok) {
            return "error";
        }
        lockAuth();
        s_accessToken = jsonString(doc["access_token"]);
        std::string newRefresh = jsonString(doc["refresh_token"]);
        if (!newRefresh.empty()) s_refreshToken = newRefresh;
        int expiresIn = doc["expires_in"] | 3600;
        s_tokenExpiresAt = clockValid() ? (uint32_t)(nowEpoch() + expiresIn - 60) : 0;
        s_authRevoked = false;
        saveTokens();
        unlockAuth();
        ESP_LOGI(TAG, "authorized! tokens saved.");
        return "authorized";
    }

    if (resp.status == 403 || resp.status == 400) {
        JsonDocument doc(&s_jsonAllocator);
        if (deserializeJson(doc, resp.body.c_str(), resp.body.size()) == DeserializationError::Ok) {
            std::string err = jsonString(doc["error"]);
            if (err == "authorization_pending") return "pending";
            if (err == "slow_down") return "slow_down";
            if (err == "expired_token") return "expired";
        }
    }

    ESP_LOGW(TAG, "poll failed: %d %s", resp.status, resp.body.c_str());
    return "error";
}

// ---------- Token refresh ----------

enum class RefreshResult { Success, NetworkError, AuthRejected, OtherError };

static RefreshResult refreshAttempt() {
    std::string clientId = device_config_client_id();
    if (clientId.empty()) return RefreshResult::OtherError;
    std::string body = "grant_type=refresh_token"
                       "&client_id=" + urlEncode(clientId) +
                       "&refresh_token=" + urlEncode(s_refreshToken);
    HttpResponse resp = httpPost(std::string(AUTH_BASE) + "/oauth/token",
                                 body, "application/x-www-form-urlencoded");

    if (resp.status < 0) {
        ESP_LOGW(TAG, "refresh network error");
        return RefreshResult::NetworkError;
    }

    if (resp.status == 200) {
        JsonDocument doc(&s_jsonAllocator);
        if (deserializeJson(doc, resp.body.c_str(), resp.body.size()) != DeserializationError::Ok) {
            ESP_LOGW(TAG, "refresh 200 but JSON parse failed");
            return RefreshResult::OtherError;
        }
        std::string newAccess = jsonString(doc["access_token"]);
        if (newAccess.empty()) return RefreshResult::OtherError;
        s_accessToken = newAccess;
        std::string newRefresh = jsonString(doc["refresh_token"]);
        if (!newRefresh.empty()) s_refreshToken = newRefresh;
        int expiresIn = doc["expires_in"] | 3600;
        s_tokenExpiresAt = clockValid() ? (uint32_t)(nowEpoch() + expiresIn - 60) : 0;
        saveTokens();
        ESP_LOGI(TAG, "token refreshed");
        return RefreshResult::Success;
    }

    bool authRejected = (resp.status == 400 || resp.status == 401 || resp.status == 403) &&
                        (contains(resp.body, "invalid_grant") ||
                         contains(resp.body, "unauthorized_client") ||
                         contains(resp.body, "invalid_client"));
    ESP_LOGW(TAG, "refresh failed: %d %s", resp.status, resp.body.c_str());
    return authRejected ? RefreshResult::AuthRejected : RefreshResult::OtherError;
}

static bool refreshTokenUnlocked() {
    if (s_refreshToken.empty()) return false;

    const int kMaxAttempts = 3;
    for (int attempt = 1; attempt <= kMaxAttempts; attempt++) {
        RefreshResult r = refreshAttempt();
        if (r == RefreshResult::Success) return true;
        if (r == RefreshResult::AuthRejected) {
            ESP_LOGW(TAG, "refresh token rejected; clearing stored auth");
            s_authRevoked = true;
            clearTokensUnlocked();
            return false;
        }
        if (attempt < kMaxAttempts) {
            ESP_LOGW(TAG, "refresh transient failure, retry %d/%d", attempt + 1, kMaxAttempts);
            vTaskDelay(pdMS_TO_TICKS(1000UL * attempt));
        }
    }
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

static PsramString apiGet(const std::string &path, int timeoutMs = 15000) {
    if (!yotoEnsureToken()) return "";

    HttpResponse resp = httpGet(std::string(API_BASE) + path, authHeaders(), timeoutMs);
    if (resp.status == 401 || resp.status == 403) {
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

// Optional probe GET: never triggers token rotation on 403/404 so probing
// scope-gated endpoints can never burn a rotating refresh token.
static int apiGetOptional(const std::string &path, PsramString &outBody, int timeoutMs = 10000) {
    outBody.clear();
    if (!yotoEnsureToken()) return -1;

    HttpResponse resp = httpGet(std::string(API_BASE) + path, authHeaders(), timeoutMs);
    if (resp.status == 401 && forceRefreshToken()) {
        resp = httpGet(std::string(API_BASE) + path, authHeaders(), timeoutMs);
    }
    if (resp.status == 200) {
        outBody = std::move(resp.body);
    }
    return resp.status;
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
    PsramString body = apiGet("/device-v2/devices/mine");
    if (body.empty()) return false;

    JsonDocument doc(&s_jsonAllocator);
    if (deserializeJson(doc, body.c_str(), body.size()) != DeserializationError::Ok) return false;

    JsonArrayConst devices = doc["devices"].as<JsonArrayConst>();
    out.clear();
    for (JsonObjectConst d : devices) {
        YotoDevice dev;
        dev.deviceId = jsonString(d["deviceId"]);
        dev.name = jsonString(d["name"]);
        if (dev.name.empty()) dev.name = "Yoto Player";
        dev.online = d["online"] | false;
        if (!dev.deviceId.empty()) out.push_back(std::move(dev));
    }

    // If no device is currently selected, pick the first online one (or devs[0]).
    if (!out.empty()) {
        lockAuth();
        bool needSelect = s_deviceId.empty();
        if (!needSelect) {
            bool found = false;
            for (const auto &d : out) {
                if (d.deviceId == s_deviceId) {
                    s_deviceName = d.name;
                    found = true;
                    break;
                }
            }
            if (!found) needSelect = true;
        }
        if (needSelect) {
            const YotoDevice *pick = &out[0];
            for (const auto &d : out) {
                if (d.online) { pick = &d; break; }
            }
            s_deviceId = pick->deviceId;
            s_deviceName = pick->name;
            saveTokens();
            ESP_LOGI(TAG, "auto-selected device: %s (%s)",
                     s_deviceId.c_str(), s_deviceName.c_str());
        }
        unlockAuth();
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
    lockAuth();
    cached = s_deviceId;
    unlockAuth();
    return cached;
}

std::string yotoGetDeviceName() {
    lockAuth();
    std::string name = s_deviceName;
    unlockAuth();
    return name;
}

void yotoSelectDeviceInMemory(const std::string &deviceId, const std::string &name) {
    lockAuth();
    if (s_deviceId != deviceId || s_deviceName != name) {
        s_deviceId = deviceId;
        s_deviceName = name;
        s_cachedMaxVolumeKnown = false;
        s_cachedMaxVolumeLimit = 100;
        s_volumeLimitFetchedMs = 0;
        s_configEndpointSupported = true;
        s_statusEndpointSupported = true;
    }
    unlockAuth();
}

void yotoSetDevice(const std::string &deviceId, const std::string &name) {
    lockAuth();
    if (s_deviceId != deviceId || s_deviceName != name) {
        s_deviceId = deviceId;
        s_deviceName = name;
        saveTokens();
        s_cachedMaxVolumeKnown = false;
        s_cachedMaxVolumeLimit = 100;
        s_volumeLimitFetchedMs = 0;
        s_configEndpointSupported = true;
        s_statusEndpointSupported = true;
    }
    unlockAuth();
    ESP_LOGI(TAG, "selected device: %s (%s)", deviceId.c_str(), name.c_str());
}

bool yotoFetchDeviceState(YotoDeviceState &out) {
    out = YotoDeviceState();
    std::string did = yotoGetDeviceId();
    if (did.empty()) return false;

    int dayLimit = -1;
    int nightLimit = -1;
    int currentVolume = -1;
    int dayMode = -1;
    bool gotAny = false;

    lockAuth();
    bool tryConfig = s_configEndpointSupported;
    bool tryStatus = s_statusEndpointSupported;
    unlockAuth();

    if (tryConfig) {
        PsramString cfgBody;
        int st = apiGetOptional("/device-v2/" + did + "/config", cfgBody);
        if (st == 200 && !cfgBody.empty()) {
            JsonDocument doc(&s_jsonAllocator);
            if (deserializeJson(doc, cfgBody.c_str(), cfgBody.size()) == DeserializationError::Ok) {
                JsonObjectConst config = doc["config"].as<JsonObjectConst>();
                if (config.isNull()) config = doc.as<JsonObjectConst>();
                dayLimit = jsonPercent(config["maxVolumeLimit"], -1);
                nightLimit = jsonPercent(config["nightMaxVolumeLimit"], -1);
                currentVolume = jsonPercent(config["volumeLevel"], currentVolume);
                gotAny = gotAny || dayLimit >= 0 || nightLimit >= 0 || currentVolume >= 0;
            }
        } else if (st == 403 || st == 404) {
            ESP_LOGI(TAG, "/device-v2/.../config not available (%d), disabling", st);
            lockAuth();
            if (s_deviceId == did) s_configEndpointSupported = false;
            unlockAuth();
        }
    }

    if (tryStatus) {
        PsramString stBody;
        int st = apiGetOptional("/device-v2/" + did + "/status", stBody);
        if (st == 200 && !stBody.empty()) {
            JsonDocument doc(&s_jsonAllocator);
            if (deserializeJson(doc, stBody.c_str(), stBody.size()) == DeserializationError::Ok) {
                JsonObjectConst root = doc.as<JsonObjectConst>();
                JsonObjectConst status = root["status"].as<JsonObjectConst>();
                if (status.isNull()) status = root;

                dayMode = jsonPercent(status["dayMode"], -1);
                currentVolume = jsonPercent(status["userVolumePercentage"], currentVolume);
                currentVolume = jsonPercent(status["systemVolumePercentage"], currentVolume);
                out.batteryLevel = jsonPercent(status["batteryLevelPercentage"],
                                               jsonPercent(status["batteryLevel"], -1));
                if (!status["isOnline"].isNull()) out.online = status["isOnline"] | true;
                else if (!status["online"].isNull()) out.online = status["online"] | true;

                std::string active = jsonString(status["activeCard"]);
                if (active.empty()) active = jsonString(status["cardId"]);
                if (active != "none") out.activeCardId = active;
                std::string chKey = jsonString(status["chapterKey"]);
                if (chKey.empty()) chKey = jsonString(status["currentChapterKey"]);
                if (chKey.empty()) chKey = jsonString(status["chapter"]);
                if (chKey != "none") out.activeChapterKey = chKey;
                out.playbackStatus = jsonString(status["playbackStatus"]);
                gotAny = true;
            }
        } else if (st == 403 || st == 404) {
            ESP_LOGI(TAG, "/device-v2/.../status not available (%d), disabling", st);
            lockAuth();
            if (s_deviceId == did) s_statusEndpointSupported = false;
            unlockAuth();
        }
    }

    int selectedLimit = -1;
    if (dayMode == 0 && nightLimit >= 0) selectedLimit = nightLimit;
    else if (dayLimit >= 0) selectedLimit = dayLimit;
    else if (nightLimit >= 0) selectedLimit = nightLimit;

    if (selectedLimit >= 0) {
        out.maxVolumeLimit = selectedLimit;
        out.maxKnown = true;
        lockAuth();
        if (s_deviceId == did) {
            s_cachedMaxVolumeLimit = selectedLimit;
            s_cachedMaxVolumeKnown = true;
            s_volumeLimitFetchedMs = uptimeMs();
        }
        unlockAuth();
    }
    out.currentVolume = currentVolume;
    out.dayMode = dayMode;
    return gotAny;
}

// ---------- Library ----------

using LibraryBody = PsramString;

static bool fetchLibraryPath(const char *path, LibraryBody &body) {
    body.clear();
    if (!yotoEnsureToken()) return false;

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
    body = std::move(resp.body);
    s_lastLibraryBodyBytes = body.size();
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
    std::string url = firstString(cover, card, "imageL", "imageS", "image");
    if (!url.empty()) return url;
    url = firstString(cover, card, "imageUrl", "coverUrl", "coverImage");
    if (!url.empty()) return url;
    JsonObjectConst cardCover = nestedObject(card, "cover");
    url = firstString(cardCover, meta, "imageL", "imageS", "image");
    if (!url.empty()) return url;
    JsonObjectConst content = nestedObject(card, "content");
    JsonObjectConst contentCover = nestedObject(content, "cover");
    return firstString(contentCover, content, "imageL", "imageS", "image");
}

static JsonObjectConst cardContentObject(JsonObjectConst outer) {
    JsonObjectConst card = outer["card"].as<JsonObjectConst>();
    if (!card.isNull()) return card;
    if (!outer["metadata"].isNull() || !outer["title"].isNull()) return outer;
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

struct SeriesInfoParsed {
    std::string series;
    int sequenceNumber = -1;
};

static SeriesInfoParsed parseSeries(JsonObjectConst meta) {
    SeriesInfoParsed out;
    std::string note = sanitizeText(jsonString(meta["note"]));
    size_t hashPos = note.rfind('#');
    bool noteMatched = false;
    if (hashPos != std::string::npos && hashPos > 0) {
        size_t numPos = hashPos + 1;
        while (numPos < note.size() && note[numPos] == ' ') numPos++;
        if (numPos < note.size() && std::isdigit((unsigned char)note[numPos])) {
            int seq = 0;
            size_t cur = numPos;
            while (cur < note.size() && std::isdigit((unsigned char)note[cur])) {
                seq = seq * 10 + (note[cur] - '0');
                cur++;
            }
            while (cur < note.size() && note[cur] == ' ') cur++;
            if (seq > 0 && cur == note.size()) {
                out.series = sanitizeText(note.substr(0, hashPos));
                out.sequenceNumber = seq;
                noteMatched = !out.series.empty();
            }
        }
    }
    if (!noteMatched) {
        out.series = sanitizeText(jsonString(meta["series"]));
        int seq = meta["sequence_number"] | -1;
        if (seq <= 0) seq = meta["sequenceNumber"] | -1;
        out.sequenceNumber = seq;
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
                if (!fn(objStart, objLen)) return true;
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
            return false;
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

static bool jsonLooksRich(const std::string &json) {
    return json.find("\"chapters\"") != std::string::npos ||
           json.find("\"description\"") != std::string::npos;
}

static void cacheLibraryDetailSidecars(const char *json, size_t len) {
    if (!sdcache::ready() || !json || !len) return;
    unsigned saved = 0;
    forEachCardObject(json, len, [&](const char *objStart, size_t objLen) {
        std::string cardJson(objStart, objLen);
        std::string id = cardIdFromDetailJson(cardJson);
        if (!id.empty()) {
            std::string existing;
            if (!sdcache::loadDetailJson(id, existing)) {
                if (sdcache::saveDetailJson(id, cardJson.c_str(), cardJson.size())) {
                    saved++;
                }
            } else if (existing != cardJson &&
                       (jsonLooksRich(cardJson) || !jsonLooksRich(existing))) {
                if (sdcache::saveDetailJson(id, cardJson.c_str(), cardJson.size())) {
                    saved++;
                }
            }
        }
        vTaskDelay(1);
        return true;
    });
    if (saved) ESP_LOGI(TAG, "cached/updated %u card detail sidecars", saved);
}

static void fillDetailFromObjects(JsonObjectConst card, JsonObjectConst meta,
                                  JsonObjectConst content, YotoCardDetail &out) {
    if (!meta.isNull()) {
        if (out.description.empty())
            out.description = sanitizeText(firstString(meta, card, "description", "shortDescription", "summary"));
        if (out.author.empty()) out.author = sanitizeText(firstString(meta, card, "author", "artist"));
        if (out.narrator.empty()) out.narrator = sanitizeText(firstString(meta, card, "narrator", "readBy"));
        if (out.genre.empty()) out.genre = sanitizeText(firstString(meta, card, "genre", "category"));
        if (out.language.empty()) out.language = languageFrom(meta, card);
        if (out.duration <= 0) {
            JsonObjectConst media = meta["media"].as<JsonObjectConst>();
            out.duration = firstInt(meta, media, "duration", "durationSeconds");
        }
        if (out.series.empty()) {
            SeriesInfoParsed si = parseSeries(meta);
            out.series = si.series;
            out.sequenceNumber = si.sequenceNumber;
        }
    }
    if (!content.isNull()) {
        if (out.chapterCount == 0) {
            JsonArrayConst chapters = content["chapters"].as<JsonArrayConst>();
            out.chapterCount = (int)chapters.size();
            int chIdx = 0;
            for (JsonObjectConst ch : chapters) {
                chIdx++;
                JsonArrayConst tracks = ch["tracks"].as<JsonArrayConst>();
                out.trackCount += (int)tracks.size();
                if (out.chapters.size() < 64) {
                    YotoChapter yc;
                    yc.key = jsonString(ch["key"]);
                    yc.title = sanitizeText(jsonString(ch["title"]));
                    if (yc.title.empty()) yc.title = "Chapter " + std::to_string(chIdx);
                    yc.duration = ch["duration"] | 0;
                    if (yc.duration <= 0) {
                        int sum = 0;
                        for (JsonObjectConst tr : tracks) sum += (tr["duration"] | 0);
                        yc.duration = sum;
                    }
                    out.chapters.push_back(std::move(yc));
                }
            }
        }
        JsonObjectConst contentMeta = content["metadata"].as<JsonObjectConst>();
        fillDetailFromObjects(content, contentMeta, JsonObjectConst(), out);
    }
}

static bool parseCardDetailJson(const std::string &cardJson, YotoCardDetail &out) {
    s_lastDetailJsonBytes = cardJson.size();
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
        out.description = sanitizeText(findStringRecursive(root, "description", "shortDescription", "summary"));
    if (out.author.empty()) out.author = sanitizeText(findStringRecursive(root, "author", "artist"));
    if (out.narrator.empty()) out.narrator = sanitizeText(findStringRecursive(root, "narrator", "readBy"));
    if (out.genre.empty()) out.genre = sanitizeText(findStringRecursive(root, "genre", "category"));
    if (out.language.empty()) out.language = findStringRecursive(root, "language", "locale");
    if (out.series.empty()) out.series = sanitizeText(findStringRecursive(root, "series"));
    if (out.sequenceNumber <= 0)
        out.sequenceNumber = findIntRecursive(root, "sequence_number", "sequenceNumber");
    if (out.duration <= 0) out.duration = findIntRecursive(root, "duration", "durationSeconds");

    ESP_LOGI(TAG, "detail parsed desc=%u author=%u series=%u ch=%d dur=%d",
             (unsigned)out.description.size(), (unsigned)out.author.size(),
             (unsigned)out.series.size(), out.chapterCount, out.duration);
    return !out.description.empty() || !out.author.empty() || !out.genre.empty() ||
           !out.series.empty() || out.duration > 0 || out.chapterCount > 0;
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

    yc.title = sanitizeText(firstString(outer, card, "title", "name"));
    if (yc.title.empty()) {
        yc.title = sanitizeText(jsonString(meta["title"]));
        if (yc.title.empty()) yc.title = "Untitled";
    }
    yc.author = sanitizeText(firstString(meta, card, "author", "artist"));
    yc.coverUrl = coverUrlFrom(card, meta);
    yc.playbackType = playbackTypeFrom(outer, card, meta);
    toLowerInPlace(yc.playbackType);
    yc.duration = firstInt(meta, media, "duration", "durationSeconds");
    SeriesInfoParsed si = parseSeries(meta);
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

bool yotoFetchRawContentJson(const std::string &cardId, std::string &outJson) {
    outJson.clear();
    if (cardId.empty()) return false;
    PsramString body = apiGet("/content/" + cardId);
    if (body.empty()) return false;
    s_lastDetailJsonBytes = body.size();
    outJson.assign(body.c_str(), body.size());
    return true;
}

bool yotoFetchRawLibraryJson(std::string &outJson) {
    outJson.clear();
    LibraryBody body;
    if (!fetchLibraryPath("/card/family/library", body)) return false;
    outJson.assign(body.data(), body.size());
    return true;
}

bool yotoParseCachedCardChapters(const std::string &cardId, std::vector<YotoChapter> &out) {
    out.clear();
    if (cardId.empty()) return false;
    std::string cachedJson;
    if (!sdcache::loadDetailJson(cardId, cachedJson)) return false;
    YotoCardDetail det;
    if (!parseCardDetailJson(cachedJson, det) || det.chapters.empty()) return false;
    out = std::move(det.chapters);
    return true;
}

bool yotoFetchCardDetail(const std::string &cardId, YotoCardDetail &out) {
    out = YotoCardDetail();

    std::string cachedJson;
    bool haveSidecar = false;
    if (sdcache::loadDetailJson(cardId, cachedJson)) {
        ESP_LOGI(TAG, "detail %s from SD sidecar (%u bytes)", cardId.c_str(),
                 (unsigned)cachedJson.size());
        haveSidecar = parseCardDetailJson(cachedJson, out);
        if (haveSidecar && !out.description.empty() && !out.chapters.empty()) {
            return true;
        }
    }

    PsramString body = apiGet("/content/" + cardId);
    if (body.empty()) {
        return haveSidecar ? true : yotoFetchFamilyLibraryCardDetail(cardId, out);
    }

    s_lastDetailJsonBytes = body.size();
    std::string liveJson(body.c_str(), body.size());
    YotoCardDetail live;
    if (!parseCardDetailJson(liveJson, live)) {
        return haveSidecar ? true : yotoFetchFamilyLibraryCardDetail(cardId, out);
    }

    if (out.description.empty() && !live.description.empty()) out.description = live.description;
    if (out.author.empty() && !live.author.empty())           out.author = live.author;
    if (out.narrator.empty() && !live.narrator.empty())       out.narrator = live.narrator;
    if (out.genre.empty() && !live.genre.empty())             out.genre = live.genre;
    if (out.language.empty() && !live.language.empty())       out.language = live.language;
    if (out.series.empty() && !live.series.empty()) {
        out.series = live.series;
        out.sequenceNumber = live.sequenceNumber;
    }
    if (out.duration <= 0 && live.duration > 0) out.duration = live.duration;
    if (out.chapters.empty() && !live.chapters.empty()) {
        out.chapters = std::move(live.chapters);
        out.chapterCount = live.chapterCount;
        out.trackCount = live.trackCount;
    } else if (out.chapterCount == 0 && live.chapterCount > 0) {
        out.chapterCount = live.chapterCount;
        out.trackCount = live.trackCount;
    }

    if (!out.description.empty() || !out.chapters.empty()) {
        sdcache::saveDetailJson(cardId, liveJson.c_str(), liveJson.size());
    }
    if (out.description.empty() && !haveSidecar) {
        yotoFetchFamilyLibraryCardDetail(cardId, out);
    }
    return true;
}

// ---------- Player control ----------

bool yotoPlayCard(const std::string &cardId, const std::string &chapterKey) {
    std::string did = yotoGetDeviceId();
    if (did.empty()) return false;
    JsonDocument doc(&s_jsonAllocator);
    doc["uri"] = "https://yoto.io/" + cardId;
    if (!chapterKey.empty()) {
        doc["chapterKey"] = chapterKey;
    }
    std::string payload;
    serializeJson(doc, payload);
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

    lockAuth();
    bool needFetch = (s_configEndpointSupported || s_statusEndpointSupported) &&
                     (!s_cachedMaxVolumeKnown || uptimeMs() - s_volumeLimitFetchedMs > kVolumeLimitTtlMs);
    unlockAuth();

    if (needFetch) {
        YotoDeviceState state;
        yotoFetchDeviceState(state);
    }

    lockAuth();
    int limit = s_cachedMaxVolumeKnown ? s_cachedMaxVolumeLimit : 100;
    unlockAuth();

    vol = std::max(0, std::min(limit, vol));
    std::string payload = "{\"volume\":" + std::to_string(vol) + "}";
    return apiPost("/device-v2/" + did + "/command/volume/set", payload);
}

// ---------- Cover download + PNG decode ----------

static uint8_t *s_rawBuf = nullptr;
static const size_t kRawBufSize = 512 * 1024;

static void ensureNetBuffers() {
    if (!s_rawBuf) {
        s_rawBuf = (uint8_t *)heap_caps_malloc(kRawBufSize, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }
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

static void fillRgb565Background(uint8_t *buf, size_t pixels, uint16_t color565) {
    uint8_t lo = (uint8_t)(color565 & 0xFF);
    uint8_t hi = (uint8_t)(color565 >> 8);
    for (size_t i = 0; i < pixels; i++) {
        buf[i * 2]     = lo;
        buf[i * 2 + 1] = hi;
    }
}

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
        ctx->outH = std::max(1, (int)((uint64_t)h * sz / w));
    } else {
        ctx->outW = std::max(1, (int)((uint64_t)w * sz / h));
    }
    ctx->offX = (sz - ctx->outW) / 2;
    ctx->offY = (sz - ctx->outH) / 2;
    // Deep slate card background (#1C2533 -> RGB565 0x1926) for letterbox bars.
    fillRgb565Background(ctx->rgb565, (size_t)sz * sz, 0x1926);
    ctx->initialized = true;
}

static void pngleCoverDraw(pngle_t *pngle, uint32_t x, uint32_t y, uint32_t w, uint32_t h,
                           const uint8_t rgba[4]) {
    PngleCoverDecode *ctx = (PngleCoverDecode *)pngle_get_user_data(pngle);
    if (!ctx || !ctx->initialized || !ctx->rgb565 || ctx->pngW == 0 || ctx->pngH == 0) return;

    uint8_t r = rgba[0], g = rgba[1], b = rgba[2], a = rgba[3];
    if (a < 255) {  // blend transparent artwork onto crisp white paper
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

static bool isYotoCdnUrl(const std::string &url) {
    size_t schemeEnd = url.find("://");
    size_t hostStart = (schemeEnd == std::string::npos) ? 0 : (schemeEnd + 3);
    size_t hostEnd = url.find_first_of("/?:#", hostStart);
    std::string host = (hostEnd == std::string::npos)
                           ? url.substr(hostStart)
                           : url.substr(hostStart, hostEnd - hostStart);
    toLowerInPlace(host);
    auto endsWith = [&](const char *suffix) -> bool {
        size_t slen = strlen(suffix);
        if (host.size() < slen) return false;
        return host.compare(host.size() - slen, slen, suffix) == 0;
    };
    return host == "yotoplay.com" || endsWith(".yotoplay.com") ||
           host == "yoto.io" || endsWith(".yoto.io");
}

#if defined(LV_USE_TJPGD) && LV_USE_TJPGD
struct JpegCoverDecode {
    const uint8_t *src = nullptr;
    size_t srcSize = 0;
    size_t srcPos = 0;
    uint8_t *rgb565 = nullptr;
    int thumbSize = THUMB_SIZE;
    int jpgW = 0;
    int jpgH = 0;
    int outW = 0;
    int outH = 0;
    int offX = 0;
    int offY = 0;
};

static size_t tjpgdInput(JDEC *jd, uint8_t *buff, size_t nbyte) {
    JpegCoverDecode *ctx = static_cast<JpegCoverDecode *>(jd->device);
    if (!ctx || !ctx->src) return 0;
    size_t avail = (ctx->srcPos < ctx->srcSize) ? (ctx->srcSize - ctx->srcPos) : 0;
    size_t n = std::min(nbyte, avail);
    if (buff && n > 0) {
        memcpy(buff, ctx->src + ctx->srcPos, n);
    }
    ctx->srcPos += n;
    return n;
}

static int tjpgdOutput(JDEC *jd, void *bitmap, JRECT *rect) {
    JpegCoverDecode *ctx = static_cast<JpegCoverDecode *>(jd->device);
    if (!ctx || !ctx->rgb565 || !bitmap || !rect || ctx->jpgW <= 0 || ctx->jpgH <= 0) return 0;

    const uint8_t *src = static_cast<const uint8_t *>(bitmap);
    const int rw = (int)rect->right - (int)rect->left + 1;
    const int sz = ctx->thumbSize;

    for (int sy = (int)rect->top; sy <= (int)rect->bottom; sy++) {
        int dy0 = ctx->offY + (int)((uint64_t)sy * ctx->outH / ctx->jpgH);
        int dy1 = ctx->offY + (int)(((uint64_t)(sy + 1) * ctx->outH + ctx->jpgH - 1) / ctx->jpgH);
        dy0 = std::max(0, std::min(sz, dy0));
        dy1 = std::max(0, std::min(sz, dy1));
        if (dy1 <= dy0) continue;

        const uint8_t *srow = src + (size_t)(sy - (int)rect->top) * (size_t)rw * 3;
        for (int sx = (int)rect->left; sx <= (int)rect->right; sx++) {
            int dx0 = ctx->offX + (int)((uint64_t)sx * ctx->outW / ctx->jpgW);
            int dx1 = ctx->offX + (int)(((uint64_t)(sx + 1) * ctx->outW + ctx->jpgW - 1) / ctx->jpgW);
            dx0 = std::max(0, std::min(sz, dx0));
            dx1 = std::max(0, std::min(sz, dx1));
            if (dx1 <= dx0) continue;

            const uint8_t *pxRgb = srow + (size_t)(sx - (int)rect->left) * 3;
            uint16_t px = ((uint16_t)(pxRgb[0] >> 3) << 11) |
                          ((uint16_t)(pxRgb[1] >> 2) << 5) |
                          (uint16_t)(pxRgb[2] >> 3);
            uint8_t lo = (uint8_t)(px & 0xFF);
            uint8_t hi = (uint8_t)(px >> 8);
            for (int yy = dy0; yy < dy1; yy++) {
                uint8_t *drow = ctx->rgb565 + ((size_t)yy * sz + dx0) * 2;
                for (int xx = dx0; xx < dx1; xx++) {
                    drow[0] = lo;
                    drow[1] = hi;
                    drow += 2;
                }
            }
        }
    }
    return 1;
}

static bool decodeJpegCover(const uint8_t *data, size_t dataSize, uint8_t *rgb565, int sz) {
    const size_t kWorkSize = 8192;
    void *work = heap_caps_malloc(kWorkSize, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!work) return false;

    JpegCoverDecode ctx;
    ctx.src = data;
    ctx.srcSize = dataSize;
    ctx.rgb565 = rgb565;
    ctx.thumbSize = sz;

    JDEC jd = {};
    JRESULT res = jd_prepare(&jd, tjpgdInput, work, kWorkSize, &ctx);
    if (res != JDR_OK || jd.width == 0 || jd.height == 0) {
        ESP_LOGW(TAG, "tjpgd prepare failed: %d", (int)res);
        heap_caps_free(work);
        return false;
    }

    ctx.jpgW = (int)jd.width;
    ctx.jpgH = (int)jd.height;
    ctx.outW = sz;
    ctx.outH = sz;
    if ((uint64_t)jd.width * sz > (uint64_t)jd.height * sz) {
        ctx.outH = std::max(1, (int)((uint64_t)jd.height * sz / jd.width));
    } else {
        ctx.outW = std::max(1, (int)((uint64_t)jd.width * sz / jd.height));
    }
    ctx.offX = (sz - ctx.outW) / 2;
    ctx.offY = (sz - ctx.outH) / 2;
    fillRgb565Background(rgb565, (size_t)sz * sz, 0x1926);

    res = jd_decomp(&jd, tjpgdOutput, 0);
    heap_caps_free(work);
    if (res != JDR_OK) {
        ESP_LOGW(TAG, "tjpgd decomp failed: %d", (int)res);
        return false;
    }
    return true;
}
#endif  // LV_USE_TJPGD

bool yotoDownloadCover(const std::string &url, uint8_t **outRgb565, int thumbSize) {
    if (outRgb565) *outRgb565 = nullptr;
    if (url.empty() || !outRgb565) return false;
    ensureNetBuffers();
    if (!s_rawBuf) return false;

    const int sz = thumbSize > 0 ? thumbSize : THUMB_SIZE;
    const int quality = sz > 144 ? 85 : 70;
    std::string downloadUrl = isYotoCdnUrl(url)
                                  ? appendImageResizeParams(url, sz, quality)
                                  : url;

    HttpHeaders headers = {{"Accept", "image/png,image/jpeg,*/*"}};
    int got = httpDownload(downloadUrl, s_rawBuf, kRawBufSize, headers, 20000);
    if (got <= 0) return false;

    bool isPng = (got >= 4 && s_rawBuf[0] == 0x89 && s_rawBuf[1] == 'P' &&
                  s_rawBuf[2] == 'N' && s_rawBuf[3] == 'G');
    bool isJpg = (got >= 3 && s_rawBuf[0] == 0xFF && s_rawBuf[1] == 0xD8);

    if (!isPng && !isJpg) {
        ESP_LOGW(TAG, "cover: unknown format (0x%02X 0x%02X)", s_rawBuf[0], s_rawBuf[1]);
        return false;
    }

    size_t outBytes = (size_t)sz * sz * 2;
    uint8_t *rgb565 = psram_alloc_aligned64(outBytes);
    if (!rgb565) {
        ESP_LOGW(TAG, "RGB565 alloc failed");
        return false;
    }

    if (isJpg) {
#if defined(LV_USE_TJPGD) && LV_USE_TJPGD
        if (!decodeJpegCover(s_rawBuf, (size_t)got, rgb565, sz)) {
            heap_caps_free(rgb565);
            return false;
        }
        psram_sync_c2m(rgb565, outBytes);
        *outRgb565 = rgb565;
        return true;
#else
        ESP_LOGW(TAG, "cover: JPEG received but LV_USE_TJPGD disabled");
        heap_caps_free(rgb565);
        return false;
#endif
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
        size_t chunk = std::min((size_t)2048, (size_t)got - consumed);
        int fed = pngle_feed(pngle, s_rawBuf + consumed, chunk);
        if (fed < 0) {
            ESP_LOGW(TAG, "pngle decode failed: %s", pngle_error(pngle));
            pngle_destroy(pngle);
            heap_caps_free(rgb565);
            return false;
        }
        consumed += (size_t)fed;
        if (fed == 0) {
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

    psram_sync_c2m(rgb565, outBytes);
    pngle_destroy(pngle);
    *outRgb565 = rgb565;
    return true;
}

YotoApiMemoryStats yotoApiMemoryStats() {
    YotoApiMemoryStats stats;
    stats.coverScratchBytes = s_rawBuf ? kRawBufSize : 0;
    stats.lastLibraryBodyBytes = s_lastLibraryBodyBytes;
    stats.lastDetailJsonBytes = s_lastDetailJsonBytes;
    return stats;
}
