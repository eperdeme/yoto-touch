// main_emu.cpp — Headless LVGL 9 emulator for yoto-touch (1024x600).
// Supports --shot <home|grid|detail|player|browse_series|browse_authors|settings|home_autumn|home_christmas|home_daylight|auth_qr|setup|dev> --out <file.ppm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unistd.h>
#include <vector>

#include "app/app_state.h"
#include "app/config.h"
#include "app/device_config.h"
#include "app/psram.h"
#include "board/board.h"
#include "esp_lvgl_port.h"
#include "fixtures.h"
#include "host_board.h"
#include "host_http.h"
#include "host_runtime.h"
#include "net/net_task.h"
#include "net/yoto_api.h"
#include "storage/sd_cache.h"
#include "ui/ui.h"
#include "ui/ui_internal.h"

static void setupEmuData(bool authenticated) {
    char sdDir[64];
    snprintf(sdDir, sizeof(sdDir), "/tmp/yoto_emu_sd_%d", (int)getpid());
    std::string cmd = std::string("rm -rf ") + sdDir + " && mkdir -p " + sdDir;
    if (system(cmd.c_str()) != 0) abort();

    host_runtime_reset();
    host_http_reset();
    host_sd_set_root(sdDir);
    host_sd_set_mounted(true);
    host_wifi_set_connected(true);
    host_board_init();
    sdcache::begin();
    fixtures::installDefaultHttpMocks();

    if (authenticated) {
        host_nvs_set_str("yoto_auth", "refresh", "ref-1");
        host_nvs_set_str("yoto_auth", "access", "acc-1");
        host_nvs_set_str("yoto_auth", "device", "dev-bedroom");
        host_nvs_set_str("yoto_auth", "dev_name", "Bedroom Yoto");
    }

    yotoApiInit();
    device_config_init();
    app_state_init();

    if (authenticated) {
        YotoCardList cards;
        if (yotoFetchLibrary(cards)) {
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
            sdcache::saveManifest("emu-v9", metas);

            // Warm covers onto SD so UI and Browse grids display decoded PNGs cleanly.
            for (size_t i = 0; i < cards.size(); i++) {
                uint8_t *rgb = nullptr;
                if (yotoDownloadCover(cards[i].coverUrl, &rgb, THUMB_SIZE)) {
                    sdcache::saveCover(cards[i].cardId, rgb, THUMB_BYTES);
                    cover_cache_insert(cards[i].cardId, rgb);
                }
            }
        }
        g_app.nowPlayingId = "card-01";
        g_app.nowPlayingTitle = "The Gruffalo";
        g_app.isPlaying = true;
    }

    ui_init();
    board_backlight_set(g_app.brightness);
    net_task_start();
    host_step_ms(220);
}

static void waitForNetSync(uint32_t ms = 300) {
    for (uint32_t t = 0; t < ms; t += 20) {
        usleep(10000);
        host_step_ms(20);
    }
}

int main(int argc, char **argv) {
    std::string shot = "grid";
    std::string outPath = "/tmp/yoto_shot.ppm";

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--shot") == 0 && i + 1 < argc) {
            shot = argv[++i];
        } else if (strcmp(argv[i], "--out") == 0 && i + 1 < argc) {
            outPath = argv[++i];
        } else {
            fprintf(stderr, "Usage: %s --shot <home|grid|detail|player|browse_series|browse_authors|settings|home_autumn|home_christmas|home_daylight|auth_qr|setup|dev> --out <file.ppm>\n", argv[0]);
            return 1;
        }
    }

    if (shot == "auth_qr") {
        setupEmuData(false);
        lvgl_port_lock(0);
        ui_show_auth_overlay("ABCD-1234", "https://yoto.io/link?user_code=ABCD-1234");
        lvgl_port_unlock();
        host_step_ms(120);
    } else if (shot == "setup") {
        setupEmuData(false);
        lvgl_port_lock(0);
        ui_show_setup_overlay();
        lvgl_port_unlock();
        host_step_ms(120);
    } else {
        setupEmuData(true);
        waitForNetSync(250);

        if (shot == "home") {
            host_touch_tap(48, 62);   // Editorial Home tab
            waitForNetSync(200);
        } else if (shot == "grid") {
            host_touch_tap(48, 152);  // Library tab
            waitForNetSync(200);
        } else if (shot == "detail") {
            host_touch_tap(48, 152);  // Library tab
            waitForNetSync(150);
            host_touch_tap(362, 173); // Tap a series card (Bedtime Stories by Mum)
            waitForNetSync(350);      // Allow 320px cover + detail metadata/chapters to load
        } else if (shot == "player") {
            host_touch_tap(732, 562); // Tap Floating Mini-Player pill
            waitForNetSync(250);
        } else if (shot == "browse_series") {
            host_touch_tap(48, 242);  // Series tab on Navigation Rail
            host_step_ms(120);
        } else if (shot == "browse_authors") {
            host_touch_tap(48, 332);  // Authors tab on Navigation Rail
            host_step_ms(120);
        } else if (shot == "settings") {
            host_touch_tap(48, 554);  // Settings cog on Navigation Rail
            host_step_ms(120);
        } else if (shot == "home_autumn") {
            host_touch_tap(48, 554);
            host_step_ms(80);
            host_touch_tap(512, 205); // Autumn
            host_step_ms(80);
            host_touch_tap(40, 300);  // Close Settings
            host_step_ms(120);
        } else if (shot == "home_christmas") {
            host_touch_tap(48, 554);
            host_step_ms(80);
            host_touch_tap(752, 205); // Christmas
            host_step_ms(80);
            host_touch_tap(40, 300);  // Close Settings
            host_step_ms(120);
        } else if (shot == "home_daylight") {
            host_touch_tap(48, 554);
            host_step_ms(80);
            host_touch_tap(752, 293); // Daylight (row 1, col 2)
            host_step_ms(80);
            host_touch_tap(40, 300);  // Close Settings
            host_step_ms(120);
        } else if (shot == "dev") {
            for (int i = 0; i < 5; i++) {
                host_touch_tap(976, 30);
            }
            host_step_ms(120);
        } else {
            fprintf(stderr, "Unknown --shot: %s\n", shot.c_str());
            return 1;
        }
    }

    if (!host_save_ppm(outPath)) {
        fprintf(stderr, "Failed to write %s\n", outPath.c_str());
        return 1;
    }
    fprintf(stdout, "Saved %s (%s)\n", outPath.c_str(), shot.c_str());
    fflush(stdout);
    _exit(0);
}
