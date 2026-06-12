// net_task.cpp — bring-up network sequence on core 0.
#include "net_task.h"

#include <ctime>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"

#include "board/board.h"
#include "storage/sd_cache.h"
#include "net/yoto_api.h"
#include "ui/ui_boot.h"
#include "app/config.h"
#include "secrets.h"

static const char *TAG = "net_task";

static bool runDeviceFlow() {
    DeviceCodeResult dc = yotoStartDeviceFlow();
    if (!dc.ok) {
        ui_set_status("Pairing failed to start — retrying soon");
        return false;
    }
    ui_show_auth(dc.userCode.c_str(),
                 !dc.verificationUriComplete.empty() ? dc.verificationUriComplete.c_str()
                                                     : dc.verificationUri.c_str());
    ui_set_status("Enter the code at the URL above to pair");

    int elapsed = 0;
    while (elapsed < dc.expiresIn) {
        vTaskDelay(pdMS_TO_TICKS(dc.interval * 1000));
        elapsed += dc.interval;
        std::string r = yotoPollDeviceFlow(dc.deviceCode);
        if (r == "authorized") {
            ui_hide_auth();
            return true;
        }
        if (r == "expired" || r == "error") {
            ui_hide_auth();
            return false;
        }
        // "pending": keep polling
    }
    ui_hide_auth();
    return false;
}

static void netTask(void *) {
    ui_set_status("Connecting to WiFi (%s)...", WIFI_SSID);
    esp_err_t err = board_wifi_connect(WIFI_SSID, WIFI_PASSWORD, 30000);
    if (err != ESP_OK) {
        ui_set_status("WiFi failed (%s) — check secrets.h, rebooting in 10s",
                      esp_err_to_name(err));
        vTaskDelay(pdMS_TO_TICKS(10000));
        esp_restart();
    }

    board_sntp_start();
    ui_set_status("WiFi up. Syncing clock...");
    for (int i = 0; i < 100 && time(nullptr) < 1700000000; i++) {
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    ESP_LOGI(TAG, "epoch now %lld", (long long)time(nullptr));

    sdcache::begin();
    yotoApiInit();

    while (!yotoAuthReady()) {
        ui_set_status("Starting Yoto pairing...");
        if (!runDeviceFlow()) {
            vTaskDelay(pdMS_TO_TICKS(5000));
        }
    }

    ui_set_status("Authorized. Fetching library...");
    YotoCardList cards;
    if (yotoFetchLibrary(cards)) {
        ui_set_status("Library: %u cards. Caching manifest...", (unsigned)cards.size());

        std::vector<CardMeta> metas;
        metas.reserve(cards.size());
        for (const YotoCard &c : cards) {
            CardMeta m;
            m.id = c.cardId;
            m.title = c.title;
            m.author = c.author;
            m.coverUrl = c.coverUrl;
            m.shareType = c.shareType;
            m.playbackType = c.playbackType;
            m.series = c.series;
            m.sequenceNumber = c.sequenceNumber;
            m.duration = c.duration;
            m.addedAt = c.addedAt;
            m.lastPlayedAt = c.lastPlayedAt;
            metas.push_back(std::move(m));
        }
        sdcache::saveManifest("p4-bringup", metas);

        // Smoke-test the cover pipeline: download the first missing cover,
        // cache it, and show it on screen.
        for (const YotoCard &c : cards) {
            if (c.coverUrl.empty()) continue;
            uint8_t *rgb = nullptr;
            if (sdcache::hasCover(c.cardId)) {
                rgb = (uint8_t *)heap_caps_malloc(THUMB_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
                if (rgb && !sdcache::loadCover(c.cardId, rgb, THUMB_BYTES)) {
                    heap_caps_free(rgb);
                    rgb = nullptr;
                }
            }
            if (!rgb && yotoDownloadCover(c.coverUrl, &rgb, THUMB_SIZE)) {
                sdcache::saveCover(c.cardId, rgb, THUMB_BYTES);
            }
            if (rgb) {
                ui_show_test_cover(rgb, THUMB_SIZE);
                heap_caps_free(rgb);
                ui_set_status("%u cards — cover pipeline OK (%s)",
                              (unsigned)cards.size(), c.title.c_str());
                break;
            }
        }
    } else {
        ui_set_status("Library fetch failed — will retry in 30s");
        vTaskDelay(pdMS_TO_TICKS(30000));
    }

    // Bring-up complete; idle. (Full UI lands in Phase 3.)
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(60000));
    }
}

void net_task_start() {
    xTaskCreatePinnedToCore(netTask, "net", 12288, nullptr, 5, nullptr, 0);
}
