// device_config.cpp — NVS-backed runtime provisioning ("yoto_cfg") with
// optional compile-time secrets.h fallback and Web Serial command handler.
#include "device_config.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "nvs.h"

#include "app/config.h"
#include "board/board.h"

#if __has_include("secrets.h")
#include "secrets.h"
#endif

static const char *TAG = "device_cfg";
static const char *kCfgNs = "yoto_cfg";

static SemaphoreHandle_t s_mtx = nullptr;
static std::string s_wifiSsid;
static std::string s_wifiPass;
static std::string s_clientId;

static void ensureMutex() {
    if (!s_mtx) s_mtx = xSemaphoreCreateMutex();
}

#if defined(WIFI_SSID) || defined(WIFI_PASSWORD) || defined(YOTO_CLIENT_ID)
static bool isPlaceholder(const char *val, const char *placeholder) {
    if (!val || !val[0]) return true;
    return placeholder && strcmp(val, placeholder) == 0;
}
#endif

static std::string compiledDefaultSsid() {
#ifdef WIFI_SSID
    if (!isPlaceholder(WIFI_SSID, "your-wifi-name")) return WIFI_SSID;
#endif
    return "";
}

static std::string compiledDefaultPass() {
#ifdef WIFI_PASSWORD
    if (!isPlaceholder(WIFI_PASSWORD, "your-wifi-password")) return WIFI_PASSWORD;
#endif
    return "";
}

static std::string compiledDefaultClientId() {
#ifdef YOTO_CLIENT_ID
    if (!isPlaceholder(YOTO_CLIENT_ID, "get-one-at-dashboard.yoto.dev")) return YOTO_CLIENT_ID;
#endif
    return "";
}

static std::string nvsGetStr(nvs_handle_t h, const char *key) {
    size_t len = 0;
    if (nvs_get_str(h, key, nullptr, &len) != ESP_OK || len == 0) return "";
    std::string out(len, '\0');
    if (nvs_get_str(h, key, &out[0], &len) != ESP_OK) return "";
    if (!out.empty() && out.back() == '\0') out.pop_back();
    return out;
}

static bool nvsWriteStr(const char *key, const std::string &val) {
    nvs_handle_t h;
    if (nvs_open(kCfgNs, NVS_READWRITE, &h) != ESP_OK) return false;
    esp_err_t err = nvs_set_str(h, key, val.c_str());
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err == ESP_OK;
}

void device_config_init() {
    ensureMutex();
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    s_wifiSsid.clear();
    s_wifiPass.clear();
    s_clientId.clear();

    nvs_handle_t h;
    if (nvs_open(kCfgNs, NVS_READONLY, &h) == ESP_OK) {
        s_wifiSsid = nvsGetStr(h, "wifi_ssid");
        s_wifiPass = nvsGetStr(h, "wifi_pass");
        s_clientId = nvsGetStr(h, "client_id");
        nvs_close(h);
    }

    if (s_wifiSsid.empty()) {
        s_wifiSsid = compiledDefaultSsid();
        s_wifiPass = compiledDefaultPass();
    }
    if (s_clientId.empty()) {
        s_clientId = compiledDefaultClientId();
    }

    bool ready = !s_wifiSsid.empty() && !s_clientId.empty();
    xSemaphoreGive(s_mtx);
    ESP_LOGI(TAG, "config ready=%d (wifi=%d client=%d)", ready ? 1 : 0,
             !s_wifiSsid.empty() ? 1 : 0, !s_clientId.empty() ? 1 : 0);
}

std::string device_config_wifi_ssid() {
    ensureMutex();
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    std::string out = s_wifiSsid;
    xSemaphoreGive(s_mtx);
    return out;
}

std::string device_config_wifi_password() {
    ensureMutex();
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    std::string out = s_wifiPass;
    xSemaphoreGive(s_mtx);
    return out;
}

std::string device_config_client_id() {
    ensureMutex();
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    std::string out = s_clientId;
    xSemaphoreGive(s_mtx);
    return out;
}

bool device_config_has_wifi()     { return !device_config_wifi_ssid().empty(); }
bool device_config_has_client_id(){ return !device_config_client_id().empty(); }
bool device_config_is_ready()     { return device_config_has_wifi() && device_config_has_client_id(); }

bool device_config_set_wifi(const std::string &ssid, const std::string &password) {
    if (ssid.empty() || ssid.size() > 32 || password.size() > 64) return false;
    ensureMutex();
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    bool ok = nvsWriteStr("wifi_ssid", ssid) && nvsWriteStr("wifi_pass", password);
    if (ok) {
        s_wifiSsid = ssid;
        s_wifiPass = password;
    }
    xSemaphoreGive(s_mtx);
    return ok;
}

bool device_config_set_client_id(const std::string &clientId) {
    if (clientId.empty() || clientId.size() > 128) return false;
    for (unsigned char c : clientId) {
        if (c < 0x21 || c > 0x7E) return false;
    }
    ensureMutex();
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    bool ok = nvsWriteStr("client_id", clientId);
    if (ok) s_clientId = clientId;
    xSemaphoreGive(s_mtx);
    return ok;
}

void device_config_clear() {
    ensureMutex();
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    nvs_handle_t h;
    if (nvs_open(kCfgNs, NVS_READWRITE, &h) == ESP_OK) {
        nvs_erase_all(h);
        nvs_commit(h);
        nvs_close(h);
    }
    s_wifiSsid = compiledDefaultSsid();
    s_wifiPass = compiledDefaultPass();
    s_clientId = compiledDefaultClientId();
    xSemaphoreGive(s_mtx);
}

static bool base64Decode(const std::string &in, std::string &out) {
    out.clear();
    if (in.empty()) return true;
    auto val = [](unsigned char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };
    if (in.size() % 4 != 0) return false;
    out.reserve((in.size() / 4) * 3);
    for (size_t i = 0; i < in.size(); i += 4) {
        int a = val((unsigned char)in[i]);
        int b = val((unsigned char)in[i + 1]);
        if (a < 0 || b < 0) return false;
        int pad = 0;
        int c = 0, d = 0;
        if (in[i + 2] == '=') {
            if (in[i + 3] != '=' || i + 4 != in.size()) return false;
            pad = 2;
        } else {
            c = val((unsigned char)in[i + 2]);
            if (c < 0) return false;
            if (in[i + 3] == '=') {
                if (i + 4 != in.size()) return false;
                pad = 1;
            } else {
                d = val((unsigned char)in[i + 3]);
                if (d < 0) return false;
            }
        }
        uint32_t triple = ((uint32_t)a << 18) | ((uint32_t)b << 12) |
                          ((uint32_t)c << 6)  | (uint32_t)d;
        out += (char)((triple >> 16) & 0xFF);
        if (pad < 2) out += (char)((triple >> 8) & 0xFF);
        if (pad < 1) out += (char)(triple & 0xFF);
    }
    return true;
}

static std::string sanitizeReplyField(const std::string &s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        out += (c < 0x20 || c > 0x7E || c == ' ') ? '_' : (char)c;
    }
    return out;
}

std::string device_config_handle_console_line(const std::string &rawLine, bool *outWantReboot) {
    if (outWantReboot) *outWantReboot = false;
    std::string line = rawLine;
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n' || line.back() == ' ')) {
        line.pop_back();
    }
    size_t lead = line.find_first_not_of(" \t");
    if (lead == std::string::npos) return "";
    if (lead > 0) line = line.substr(lead);

    if (line.rfind("YOTO ", 0) != 0) return "";
    std::string args = line.substr(5);

    if (args == "PING") {
        char ip[24] = "";
        board_wifi_ip(ip, sizeof(ip));
        std::string ssid = sanitizeReplyField(device_config_wifi_ssid());
        char buf[256];
        snprintf(buf, sizeof(buf),
                 "YOTO OK fw=%s chip=esp32p4 wifi=%d has_wifi=%d has_client=%d ssid=%s ip=%s",
                 YOTO_TOUCH_VERSION,
                 board_wifi_connected() ? 1 : 0,
                 device_config_has_wifi() ? 1 : 0,
                 device_config_has_client_id() ? 1 : 0,
                 ssid.empty() ? "-" : ssid.c_str(),
                 ip[0] ? ip : "-");
        return buf;
    }

    if (args.rfind("SET WIFI ", 0) == 0) {
        std::string rest = args.substr(9);
        size_t sp = rest.find(' ');
        if (sp == std::string::npos) return "YOTO ERR usage";
        std::string ssidB64 = rest.substr(0, sp);
        std::string passB64 = rest.substr(sp + 1);
        std::string ssid, pass;
        if (!base64Decode(ssidB64, ssid) || (passB64 != "-" && !base64Decode(passB64, pass))) {
            return "YOTO ERR bad_base64";
        }
        if (passB64 == "-") pass.clear();
        if (!device_config_set_wifi(ssid, pass)) {
            return "YOTO ERR invalid_wifi";
        }
        return "YOTO OK WIFI";
    }

    if (args.rfind("SET CLIENT ", 0) == 0) {
        std::string cid = args.substr(11);
        while (!cid.empty() && cid.front() == ' ') cid.erase(cid.begin());
        if (!device_config_set_client_id(cid)) {
            return "YOTO ERR invalid_client_id";
        }
        return "YOTO OK CLIENT";
    }

    if (args == "CLEAR CONFIG") {
        device_config_clear();
        return "YOTO OK CLEAR";
    }

    if (args == "REBOOT") {
        if (outWantReboot) *outWantReboot = true;
        return "YOTO OK REBOOT";
    }

    return "YOTO ERR unknown_cmd";
}
