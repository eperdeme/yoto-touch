// board_console.cpp — USB serial line listener for browser Web Serial provisioning
// and remote device diagnostics / card JSON export.
#include "board.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "sdkconfig.h"

#if CONFIG_ESP_CONSOLE_UART_DEFAULT || CONFIG_ESP_CONSOLE_UART_CUSTOM
#include "driver/uart.h"
#include "driver/uart_vfs.h"
#elif CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
#endif

#include "app/app_state.h"
#include "app/config.h"
#include "app/device_config.h"
#include "net/net_task.h"
#include "net/ota_update.h"
#include "net/yoto_api.h"
#include "storage/sd_cache.h"

static const char *TAG = "console";

static void installConsoleRxDriver() {
#if CONFIG_ESP_CONSOLE_UART_DEFAULT || CONFIG_ESP_CONSOLE_UART_CUSTOM
    uart_port_t port = (uart_port_t)CONFIG_ESP_CONSOLE_UART_NUM;
    if (!uart_is_driver_installed(port)) {
        uart_config_t cfg = {};
        cfg.baud_rate = CONFIG_ESP_CONSOLE_UART_BAUDRATE;
        cfg.data_bits = UART_DATA_8_BITS;
        cfg.parity = UART_PARITY_DISABLE;
        cfg.stop_bits = UART_STOP_BITS_1;
        cfg.flow_ctrl = UART_HW_FLOWCTRL_DISABLE;
        cfg.source_clk = UART_SCLK_DEFAULT;
        if (uart_driver_install(port, 512, 0, 0, nullptr, 0) == ESP_OK) {
            uart_param_config(port, &cfg);
            uart_vfs_dev_use_driver(port);
        }
    }
#elif CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
    usb_serial_jtag_driver_config_t cfg = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
    cfg.rx_buffer_size = 512;
    cfg.tx_buffer_size = 512;
    if (usb_serial_jtag_driver_install(&cfg) == ESP_OK) {
        usb_serial_jtag_vfs_use_driver();
    }
#endif
}

static std::string base64Encode(const uint8_t *data, size_t len) {
    static const char kTbl[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((len + 2) / 3) * 4);
    for (size_t i = 0; i < len; i += 3) {
        uint32_t b0 = data[i];
        uint32_t b1 = (i + 1 < len) ? data[i + 1] : 0;
        uint32_t b2 = (i + 2 < len) ? data[i + 2] : 0;
        uint32_t triple = (b0 << 16) | (b1 << 8) | b2;
        out += kTbl[(triple >> 18) & 0x3F];
        out += kTbl[(triple >> 12) & 0x3F];
        out += (i + 1 < len) ? kTbl[(triple >> 6) & 0x3F] : '=';
        out += (i + 2 < len) ? kTbl[triple & 0x3F] : '=';
    }
    return out;
}

static void streamChunkedReply(const std::string &payload, const std::string &okFooter) {
    static const size_t kRawChunk = 96;  // 128 base64 chars per line
    const size_t total = payload.size();
    size_t lines = 0;
    for (size_t off = 0; off < total; off += kRawChunk) {
        size_t n = std::min(kRawChunk, total - off);
        std::string b64 = base64Encode((const uint8_t *)payload.data() + off, n);
        printf("YOTO CHUNK %s\n", b64.c_str());
        lines++;
        if ((lines % 4) == 0) {
            fflush(stdout);
            vTaskDelay(1);
        }
    }
    printf("YOTO OK %s\n", okFooter.c_str());
    fflush(stdout);
}

static bool isValidCardId(const std::string &id) {
    if (id.empty() || id.size() > 64) return false;
    for (unsigned char c : id) {
        if (!std::isalnum(c) && c != '_' && c != '-') return false;
    }
    return true;
}

static std::string sanitizeToken(const std::string &s) {
    if (s.empty()) return "-";
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        out += (c < 0x21 || c > 0x7E) ? '_' : (char)c;
    }
    return out;
}

static void appendJsonStr(std::string &out, const std::string &s) {
    out += '"';
    for (unsigned char c : s) {
        switch (c) {
        case '"':  out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                char buf[8];
                snprintf(buf, sizeof(buf), "\\u%04x", c);
                out += buf;
            } else {
                out += (char)c;
            }
            break;
        }
    }
    out += '"';
}

static std::string handleDiagnosticsLine(const std::string &rawLine) {
    std::string line = rawLine;
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n' || line.back() == ' ')) {
        line.pop_back();
    }
    size_t lead = line.find_first_not_of(" \t");
    if (lead == std::string::npos) return "";
    if (lead > 0) line = line.substr(lead);
    if (line.rfind("YOTO ", 0) != 0) return "";

    std::string args = line.substr(5);

    if (args == "SYSINFO") {
        uint64_t sdTot = 0, sdFree = 0;
        board_sd_space(&sdTot, &sdFree);
        size_t cards = 0;
        uint8_t bl = 0;
        app_state_lock();
        cards = g_app.libraryCards.size();
        bl = g_app.brightness;
        app_state_unlock();

        std::string dev = sanitizeToken(yotoGetDeviceName());
        OtaPartitionInfo otaInfo = otaGetPartitionInfo();
        char buf[360];
        snprintf(buf, sizeof(buf),
                 "YOTO OK SYSINFO fw=%s internal=%u psram=%u cards=%u covers=%u "
                 "sd_total_mb=%llu sd_free_mb=%llu rssi=%d bl=%u dev=%s ota=%s",
                 YOTO_TOUCH_VERSION,
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                 (unsigned)cards,
                 (unsigned)cover_cache_count(),
                 (unsigned long long)sdTot,
                 (unsigned long long)sdFree,
                 board_wifi_rssi(),
                 (unsigned)bl,
                 dev.c_str(),
                 otaInfo.runningLabel.c_str());
        return buf;
    }

    if (args == "LIST" || args.rfind("LIST ", 0) == 0) {
        int limit = 30;
        if (args.size() > 5) {
            int parsed = atoi(args.c_str() + 5);
            if (parsed > 0) limit = parsed;
        }
        if (limit < 1) limit = 1;
        if (limit > 1000) limit = 1000;

        struct MiniCard {
            std::string id;
            std::string title;
            std::string shareType;
            std::string author;
            std::string series;
        };
        std::vector<MiniCard> sample;
        size_t totalCards = 0;

        app_state_lock();
        totalCards = g_app.libraryCards.size();
        size_t n = std::min((size_t)limit, totalCards);
        sample.reserve(n);
        for (size_t i = 0; i < n; i++) {
            const CardMeta &c = g_app.libraryCards[i];
            sample.push_back({c.id, c.title, c.shareType, c.author, c.series});
        }
        app_state_unlock();

        std::string json = "[";
        for (size_t i = 0; i < sample.size(); i++) {
            if (i > 0) json += ',';
            json += "{\"id\":";
            appendJsonStr(json, sample[i].id);
            json += ",\"title\":";
            appendJsonStr(json, sample[i].title);
            json += ",\"shareType\":";
            appendJsonStr(json, sample[i].shareType);
            json += ",\"author\":";
            appendJsonStr(json, sample[i].author);
            json += ",\"series\":";
            appendJsonStr(json, sample[i].series);
            json += '}';
        }
        json += ']';

        char footer[96];
        snprintf(footer, sizeof(footer), "LIST count=%u total=%u bytes=%u",
                 (unsigned)sample.size(), (unsigned)totalCards, (unsigned)json.size());
        streamChunkedReply(json, footer);
        return "__STREAMED__";
    }

    if (args == "DUMP LIBRARY") {
        if (!board_wifi_connected()) return "YOTO ERR offline";
        std::string json;
        if (!net_fetch_raw_library(json, 45000)) {
            return "YOTO ERR fetch_failed";
        }
        char footer[96];
        snprintf(footer, sizeof(footer), "DUMP source=library bytes=%u", (unsigned)json.size());
        streamChunkedReply(json, footer);
        return "__STREAMED__";
    }

    if (args.rfind("DUMP SD ", 0) == 0) {
        std::string cardId = args.substr(8);
        while (!cardId.empty() && cardId.front() == ' ') cardId.erase(cardId.begin());
        if (!isValidCardId(cardId)) return "YOTO ERR invalid_card_id";

        std::string json;
        if (!sdcache::loadDetailJson(cardId, json)) {
            return "YOTO ERR not_found";
        }
        char footer[128];
        snprintf(footer, sizeof(footer), "DUMP source=sd id=%s bytes=%u",
                 cardId.c_str(), (unsigned)json.size());
        streamChunkedReply(json, footer);
        return "__STREAMED__";
    }

    if (args.rfind("DUMP LIVE ", 0) == 0) {
        std::string cardId = args.substr(10);
        while (!cardId.empty() && cardId.front() == ' ') cardId.erase(cardId.begin());
        if (!isValidCardId(cardId)) return "YOTO ERR invalid_card_id";
        if (!board_wifi_connected()) return "YOTO ERR offline";

        std::string json;
        if (!net_fetch_raw_content(cardId, json, 12000)) {
            return "YOTO ERR fetch_failed";
        }
        char footer[128];
        snprintf(footer, sizeof(footer), "DUMP source=live id=%s bytes=%u",
                 cardId.c_str(), (unsigned)json.size());
        streamChunkedReply(json, footer);
        return "__STREAMED__";
    }

    return "";
}

static void consoleTask(void *) {
    installConsoleRxDriver();
    std::string line;
    line.reserve(256);

    for (;;) {
        int ch = fgetc(stdin);
        if (ch == EOF) {
            clearerr(stdin);
            vTaskDelay(pdMS_TO_TICKS(30));
            continue;
        }
        if (ch == '\r') continue;
        if (ch == '\n') {
            if (!line.empty()) {
                std::string diagReply = handleDiagnosticsLine(line);
                if (!diagReply.empty()) {
                    line.clear();
                    if (diagReply != "__STREAMED__") {
                        printf("%s\n", diagReply.c_str());
                        fflush(stdout);
                    }
                    continue;
                }
                bool wantReboot = false;
                std::string reply = device_config_handle_console_line(line, &wantReboot);
                line.clear();
                if (!reply.empty()) {
                    printf("%s\n", reply.c_str());
                    fflush(stdout);
                }
                if (wantReboot) {
                    vTaskDelay(pdMS_TO_TICKS(150));
                    esp_restart();
                }
            }
        } else if (line.size() < 250) {
            line += (char)ch;
        }
    }
}

void board_console_start(void) {
    static bool s_started = false;
    if (s_started) return;
    s_started = true;
    xTaskCreate(consoleTask, "yoto_con", 6144, nullptr, 2, nullptr);
    ESP_LOGI(TAG, "USB provisioning console started");
}
