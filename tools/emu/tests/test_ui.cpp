// test_ui.cpp — End-to-end LVGL 9 UI interaction tests on host (1024x600):
// pagination, swipe gestures, filter buttons, A-Z rail, card detail + PLAY,
// player controls modal, browse modal, 5-tap dev modal, QR auth overlay, and
// idle-off wake-touch swallowing.
#include "test_harness.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <unistd.h>
#include <vector>

#include "app/app_state.h"
#include "app/config.h"
#include "app/device_config.h"
#include "board/board.h"
#include "esp_lvgl_port.h"
#include "fixtures.h"
#include "host_board.h"
#include "host_http.h"
#include "host_ota.h"
#include "host_runtime.h"
#include "lvgl.h"
#include "net/net_task.h"
#include "net/yoto_api.h"
#include "storage/sd_cache.h"
#include "ui/ui.h"
#include "ui/ui_internal.h"
#include "ui/ui_theme.h"

static void pumpWithNet(uint32_t ms = 250) {
    for (uint32_t t = 0; t < ms; t += 20) {
        usleep(8000);
        host_step_ms(20);
    }
}

static std::string s_sdDir;

static bool setupUiWithFixtures() {
    char sdDir[96];
    snprintf(sdDir, sizeof(sdDir), "/tmp/yoto_test_ui_%d", (int)getpid());
    s_sdDir = sdDir;
    std::string cmd = std::string("rm -rf ") + sdDir + " && mkdir -p " + sdDir;
    if (system(cmd.c_str()) != 0) return false;

    host_runtime_reset();
    host_http_reset();
    host_ota_reset();
    host_sd_set_root(sdDir);
    host_sd_set_mounted(true);
    host_wifi_set_connected(true);
    host_board_init();
    sdcache::begin();
    fixtures::installDefaultHttpMocks();

    host_nvs_set_str("yoto_auth", "refresh", "ref-1");
    host_nvs_set_str("yoto_auth", "access", "acc-1");
    host_nvs_set_str("yoto_auth", "device", "dev-bedroom");
    host_nvs_set_str("yoto_auth", "dev_name", "Bedroom Yoto");

    device_config_init();
    yotoApiInit();
    app_state_init();

    YotoCardList cards;
    if (!yotoFetchLibrary(cards)) return false;
    std::vector<CardMeta> metas;
    for (const auto &c : cards) {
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
    sdcache::saveManifest("ui-test-v9", metas);

    ui_init();
    board_backlight_set(g_app.brightness);
    net_task_start();
    pumpWithNet(300);
    return !g_app.libraryCards.empty();
}

static bool test_navigation_filters_and_az_rail() {
    TEST_ASSERT_EQ(g_app.libraryCards.size(), 22u);
    TEST_ASSERT_EQ(app_state_max_page(), 3);  // 22 cards / 10 per page = 3 pages

    // Switch from Editorial Home to Library tab via left Material 3 rail
    host_touch_tap(48, 152);
    pumpWithNet(200);

    // Next > button -> page 1; Next > again -> page 2; < Prev -> page 1
    host_touch_tap(412, 562);
    pumpWithNet(200);
    TEST_ASSERT_EQ(g_app.currentPage, 1);

    host_touch_tap(412, 562);
    pumpWithNet(200);
    TEST_ASSERT_EQ(g_app.currentPage, 2);

    // At last page, Next > does not wrap around.
    host_touch_tap(412, 562);
    pumpWithNet(120);
    TEST_ASSERT_EQ(g_app.currentPage, 2);

    host_touch_tap(246, 562);
    pumpWithNet(200);
    TEST_ASSERT_EQ(g_app.currentPage, 1);

    // Swipe left -> next page (page 2), swipe right -> prev page (page 1)
    host_touch_swipe(700, 300, 200, 300);
    pumpWithNet(200);
    TEST_ASSERT_EQ(g_app.currentPage, 2);

    host_touch_swipe(200, 300, 700, 300);
    pumpWithNet(200);
    TEST_ASSERT_EQ(g_app.currentPage, 1);

    // All filter chip on page 1 -> resets back to page 0 cleanly
    host_touch_tap(137, 32);
    pumpWithNet(150);
    TEST_ASSERT_EQ(g_app.currentPage, 0);

    // Sort cycle button (A-Z -> Z-A -> Author -> Series -> A-Z)
    TEST_ASSERT_STR_EQ(g_app.currentSort, "title");
    host_touch_tap(166, 562);
    pumpWithNet(120);
    TEST_ASSERT_STR_EQ(g_app.currentSort, "title_desc");
    host_touch_tap(166, 562);
    pumpWithNet(120);
    TEST_ASSERT_STR_EQ(g_app.currentSort, "author");
    host_touch_tap(166, 562);
    pumpWithNet(120);
    TEST_ASSERT_STR_EQ(g_app.currentSort, "series");
    host_touch_tap(166, 562);
    pumpWithNet(120);
    TEST_ASSERT_STR_EQ(g_app.currentSort, "title");

    // Podcasts filter chip -> 3 podcast cards
    host_touch_tap(620, 32);
    pumpWithNet(150);
    TEST_ASSERT_STR_EQ(g_app.currentSource, "podcasts");
    TEST_ASSERT_EQ(g_app.visibleCardIdx.size(), 3u);

    // All chip -> all 22 cards, page 0
    host_touch_tap(137, 32);
    pumpWithNet(200);
    TEST_ASSERT_STR_EQ(g_app.currentSource, "");
    TEST_ASSERT_EQ(g_app.visibleCardIdx.size(), 22u);
    TEST_ASSERT_EQ(g_app.currentPage, 0);

    // A-Z rail tap near bottom ('Z') -> jumps to page 2 (Zog)
    host_touch_tap(1002, 504);
    pumpWithNet(200);
    TEST_ASSERT_EQ(g_app.currentPage, 2);

    // Jump back to 'A' at top -> page 0
    host_touch_tap(1002, 70);
    pumpWithNet(200);
    TEST_ASSERT_EQ(g_app.currentPage, 0);
    return true;
}

static bool test_detail_view_play_and_now_playing() {
    lvgl_port_lock(0);
    ui_grid_show_tab(1);
    ui_grid_go_to_page(0, -1);
    lvgl_port_unlock();
    host_step_ms(60);
    const CardMeta *first = app_state_visible_card(0);
    TEST_ASSERT(first != nullptr);
    std::string expectedId = first->id;

    // Tap tile 0 -> opens card detail
    host_touch_tap(186, 173);
    pumpWithNet(300);
    TEST_ASSERT(ui_detail_is_open_for(expectedId));

    // Tap PLAY button -> closes detail, remembers play, sends /command/card/start
    host_http_clear_calls();
    host_touch_tap(864, 526);
    pumpWithNet(200);
    TEST_ASSERT(!ui_detail_is_open_for(expectedId));
    TEST_ASSERT_STR_EQ(g_app.nowPlayingId, expectedId);
    TEST_ASSERT(g_app.isPlaying);
    TEST_ASSERT(!g_app.recentCardIds.empty());
    TEST_ASSERT_STR_EQ(g_app.recentCardIds[0], expectedId);

    bool sawStart = false;
    for (int tries = 0; tries < 60 && !sawStart; tries++) {
        for (const auto &c : host_http_calls()) {
            if (c.url.find("/command/card/start") != std::string::npos &&
                c.body.find(expectedId) != std::string::npos) {
                sawStart = true;
                break;
            }
        }
        if (!sawStart) pumpWithNet(30);
    }
    TEST_ASSERT(sawStart);

    // Re-open tile 0, switch to Chapters tab, tap Chapter 1 -> sends chapterKey
    host_touch_tap(186, 173);
    pumpWithNet(300);
    TEST_ASSERT(ui_detail_is_open_for(expectedId));
    host_touch_tap(846, 232);  // Chapters segment
    host_step_ms(80);
    host_http_clear_calls();
    host_touch_tap(580, 298);  // First chapter row
    pumpWithNet(200);
    TEST_ASSERT(!ui_detail_is_open_for(expectedId));
    bool sawChapterStart = false;
    for (int tries = 0; tries < 60 && !sawChapterStart; tries++) {
        for (const auto &c : host_http_calls()) {
            if (c.url.find("/command/card/start") != std::string::npos &&
                c.body.find("\"chapterKey\":\"01\"") != std::string::npos) {
                sawChapterStart = true;
                break;
            }
        }
        if (!sawChapterStart) pumpWithNet(30);
    }
    TEST_ASSERT(sawChapterStart);

    // Series Prev/Next inside Detail: tile 1 ("Bedtime Stories by Mum", Family Bedtime #1) -> Book #2
    host_touch_tap(362, 173);
    pumpWithNet(300);
    TEST_ASSERT(ui_detail_is_open_for("card-09"));  // Bedtime Stories by Mum (#1)
    host_touch_tap(307, 520);  // Next Book (#2 Grandpa's Folk Songs = card-19)
    pumpWithNet(300);
    TEST_ASSERT(ui_detail_is_open_for("card-19"));
    host_touch_swipe(200, 300, 700, 300);  // Swipe right dismisses Detail
    host_step_ms(120);
    TEST_ASSERT(!ui_detail_is_open_for("card-19"));

    // Tappable Series pill inside Detail filters the grid by that series
    host_touch_tap(362, 173);
    pumpWithNet(300);
    TEST_ASSERT(ui_detail_is_open_for("card-09"));
    host_touch_tap(510, 180);  // Series pill ("Family Bedtime #1 >")
    host_step_ms(120);
    TEST_ASSERT(!ui_detail_is_open_for("card-09"));
    TEST_ASSERT_STR_EQ(g_app.currentSeries, "Family Bedtime");
    host_touch_tap(137, 32);   // All filter chip clears series filter
    host_step_ms(120);
    TEST_ASSERT(g_app.currentSeries.empty());
    return true;
}

static bool test_player_browse_and_dev_modals() {
    // Open Now Playing stage by tapping Floating Mini-Player pill
    host_touch_tap(732, 562);
    pumpWithNet(200);

    int volBefore = g_app.volume;
    host_touch_tap(894, 350);  // Volume +
    pumpWithNet(120);
    TEST_ASSERT(g_app.volume > volBefore);

    // Pause then Stop
    host_touch_tap(514, 230);  // Pause
    pumpWithNet(120);
    TEST_ASSERT(!g_app.isPlaying);

    host_touch_tap(794, 230);  // Stop (also closes Now Playing stage)
    pumpWithNet(150);
    TEST_ASSERT(g_app.nowPlayingId.empty());

    // Verify tapping outside Now Playing scrim dismisses it safely without opening underlying grid tiles.
    host_touch_tap(732, 562);
    host_step_ms(120);
    host_touch_tap(40, 300);  // Outside centered 880x500 modal
    host_step_ms(120);
    TEST_ASSERT(!ui_detail_is_open_for(app_state_visible_card(0)->id));

    // Switch to inline Series & Authors split views via Navigation Rail, then back to Home & Library
    host_touch_tap(48, 242);  // Series tab
    host_step_ms(100);
    host_touch_tap(48, 332);  // Authors tab
    host_step_ms(100);
    host_touch_tap(48, 62);   // Editorial Home tab
    host_step_ms(100);

    // Open kid-safe Settings via bottom-left cog and test live theme switching
    host_touch_tap(48, 554);  // Settings cog
    host_step_ms(100);
    host_touch_tap(512, 205); // Autumn (blacks & oranges)
    host_step_ms(80);
    TEST_ASSERT_EQ((int)g_app.themeId, (int)theme::kThemeAutumn);
    TEST_ASSERT_EQ(theme::current_id(), (int)theme::kThemeAutumn);

    host_touch_tap(752, 205); // Christmas
    host_step_ms(80);
    TEST_ASSERT_EQ((int)g_app.themeId, (int)theme::kThemeChristmas);

    host_touch_tap(272, 205); // Midnight
    host_step_ms(80);
    TEST_ASSERT_EQ((int)g_app.themeId, (int)theme::kThemeMidnight);

    host_touch_tap(40, 300);  // Dismiss Settings by tapping outside scrim
    host_step_ms(100);

    host_touch_tap(48, 152);  // Back to Library tab
    host_step_ms(100);

    // Open Developer modal via 5 rapid taps on top-right status zone, then Close
    for (int i = 0; i < 5; i++) {
        host_touch_tap(976, 30);
    }
    host_step_ms(100);
    // Close button in devModal (860x520 centered at (82,40), pad 24 -> button at x=106..386, y=482..530)
    host_touch_tap(240, 506);
    host_step_ms(100);
    return true;
}

static bool test_auth_qr_and_wake_touch_swallow() {
    // Test real Core-0 -> Core-1 OAuth QR pairing flow via net_sign_out().
    std::atomic<bool> allowToken{false};
    host_http_set_handler([&allowToken](const HttpCall &c) -> HttpResponse {
        HttpResponse r;
        if (c.url.find("/oauth/device/code") != std::string::npos) {
            r.status = 200;
            r.body = "{\"device_code\":\"dev-ui-1\",\"user_code\":\"ABCD-1234\","
                     "\"verification_uri\":\"https://yoto.io/link\","
                     "\"verification_uri_complete\":\"https://yoto.io/link?user_code=ABCD-1234\","
                     "\"expires_in\":300,\"interval\":1}";
            return r;
        }
        if (c.url.find("/oauth/token") != std::string::npos) {
            if (!allowToken.load()) {
                r.status = 403;
                r.body = "{\"error\":\"authorization_pending\"}";
            } else {
                r.status = 200;
                r.body = "{\"access_token\":\"acc-ui-2\",\"refresh_token\":\"ref-ui-2\",\"expires_in\":3600}";
            }
            return r;
        }
        if (c.url.find("/device-v2/devices/mine") != std::string::npos) {
            r.status = 200;
            r.body = fixtures::sampleDevicesJson().c_str();
            return r;
        }
        if (c.url.find("/config") != std::string::npos) {
            r.status = 200;
            r.body = fixtures::sampleDeviceConfigJson().c_str();
            return r;
        }
        if (c.url.find("/status") != std::string::npos) {
            r.status = 200;
            r.body = fixtures::sampleDeviceStatusJson().c_str();
            return r;
        }
        if (c.url.find("/card/family/library") != std::string::npos) {
            r.status = 200;
            r.body = fixtures::sampleLibraryJson().c_str();
            return r;
        }
        r.status = 404;
        return r;
    });

    net_sign_out();

    bool active = false;
    std::string code, uri;
    for (int i = 0; i < 40; i++) {
        pumpWithNet(40);
        if (net_get_auth_prompt(active, code, uri) && active) break;
    }
    TEST_ASSERT(active);
    TEST_ASSERT_STR_EQ(code, "ABCD-1234");
    host_step_ms(120);  // Let 30ms UI poll timer render QR overlay

    const uint16_t *fb = host_fb_data();
    int whitePixels = 0;
    for (int i = 0; i < BOARD_LCD_H_RES * BOARD_LCD_V_RES; i++) {
        if (fb[i] == 0xFFFF) whitePixels++;
    }
    TEST_ASSERT(whitePixels > 5000);  // QR box + text rendered

    allowToken.store(true);
    for (int i = 0; i < 60; i++) {
        pumpWithNet(50);
        if (!net_get_auth_prompt(active, code, uri) || !active) break;
    }
    TEST_ASSERT(!active);
    host_step_ms(120);  // Let 30ms UI poll timer hide auth overlay

    fixtures::installDefaultHttpMocks();
    board_touch_note_activity();
    lvgl_port_lock(0);
    ui_grid_show_tab(1);
    ui_grid_go_to_page(0, -1);
    lvgl_port_unlock();
    host_step_ms(80);

    // Test idle dim (60s) -> off (5m) -> wake touch swallowed!
    // fadeBacklightTo takes 220ms, so step 300ms for the LVGL animation to settle.
    host_clock_advance_ms(IDLE_DIM_MS + 500);
    host_step_ms(300);
    TEST_ASSERT_EQ(board_backlight_get(), (uint32_t)BL_DIM_PERCENT);
    TEST_ASSERT(!board_screen_is_off());

    host_clock_advance_ms(IDLE_OFF_MS);
    host_step_ms(60);
    TEST_ASSERT_EQ(board_backlight_get(), 0u);
    TEST_ASSERT(board_screen_is_off());
    TEST_ASSERT(host_display_is_sleeping());

    // Tap directly over tile 0 while screen is off:
    // screen MUST wake up, AND tile 0 detail view MUST NOT open!
    host_touch_tap(186, 173);
    host_step_ms(260);
    TEST_ASSERT(!board_screen_is_off());
    TEST_ASSERT(!host_display_is_sleeping());
    TEST_ASSERT(board_backlight_get() > 0);
    TEST_ASSERT(!ui_detail_is_open_for(app_state_visible_card(0)->id));
    return true;
}

static bool test_ota_update_modal() {
    host_ota_reset();
    host_reset_restart_count();

    host_http_set_handler([](const HttpCall &c) -> HttpResponse {
        HttpResponse r;
        if (c.url.find("stable/manifest.json") != std::string::npos) {
            r.status = 200;
            r.body = "{\"version\":\"9.9.9\",\"builds\":[{\"chipFamily\":\"ESP32-P4\","
                     "\"parts\":[{\"path\":\"firmware/yoto_touch.bin?v=cafe1234\",\"offset\":131072}]}]}";
            return r;
        }
        r.status = 404;
        return r;
    });

    host_ota_set_flash_handler([](const std::string &, const OtaProgressCb &cb, std::string &) {
        if (cb) {
            cb(25, 500000, 2000000);
            cb(75, 1500000, 2000000);
            cb(100, 2000000, 2000000);
        }
        return true;
    });

    // Open Dev modal (5 taps on top-right status zone)
    for (int i = 0; i < 5; i++) {
        host_touch_tap(976, 30);
    }
    host_step_ms(100);

    // Tap "Check for Updates" button (dev modal 860x520 at (82,40), pad 24 -> x=106..386, y=300..344)
    host_touch_tap(246, 322);

    NetOtaStatus st;
    for (int i = 0; i < 40; i++) {
        pumpWithNet(40);
        st = net_get_ota_status();
        if (st.state == OtaState::Available) break;
    }
    TEST_ASSERT_EQ((int)st.state, (int)OtaState::Available);
    TEST_ASSERT_STR_EQ(st.latestVersion, "9.9.9");
    host_step_ms(100);

    // Tap "Install Update" button (otaModal 640x340 at (192,130), pad 28 -> bottom-right 220x48 at (584..804, 394..442))
    host_touch_tap(694, 418);
    // Immediate second tap before netTask pumps must be ignored (button hidden/state guarded on Core 1).
    host_touch_tap(694, 418);

    for (int i = 0; i < 80; i++) {
        pumpWithNet(40);
        if (host_restart_count() > 0) break;
    }
    TEST_ASSERT_EQ(host_restart_count(), 1);
    auto calls = host_ota_flash_calls();
    TEST_ASSERT_EQ(calls.size(), 1u);
    TEST_ASSERT_STR_EQ(calls[0],
                       YOTO_WEB_INSTALLER_URL "stable/firmware/yoto_touch.bin?v=cafe1234");

    // Verify error path does not reboot and leaves modal closable
    host_reset_restart_count();
    host_ota_set_flash_handler([](const std::string &, const OtaProgressCb &, std::string &outErr) {
        outErr = "Simulated flash error";
        return false;
    });

    net_ota_install(YOTO_WEB_INSTALLER_URL "stable/firmware/yoto_touch.bin?v=cafe1234", "9.9.9");
    for (int i = 0; i < 40; i++) {
        pumpWithNet(40);
        st = net_get_ota_status();
        if (st.state == OtaState::Error) break;
    }
    TEST_ASSERT_EQ((int)st.state, (int)OtaState::Error);
    TEST_ASSERT_EQ(host_restart_count(), 0);
    host_step_ms(80);

    // Close button (bottom-left 140x48 at (220..360, 394..442))
    host_touch_tap(290, 418);
    host_step_ms(80);

    fixtures::installDefaultHttpMocks();
    host_ota_reset();
    return true;
}

static bool test_series_authors_home_cover_loading() {
    // Filter Library to "recent" so most series/author books are outside visibleCardIdx.
    lvgl_port_lock(0);
    g_app.recentCardIds = {"card-01"};
    g_app.currentSource = "recent";
    g_app.currentAuthor.clear();
    g_app.currentSeries.clear();
    ui_grid_apply_view(0);
    cover_cache_clear(ui_grid_detach_cover_dsc);
    lvgl_port_unlock();

    // Remove SD cache for Wizarding World so Series tab must download them from CDN.
    for (const char *id : {"card-04", "card-05", "card-06"}) {
        std::string p = s_sdDir + "/yoto/covers160/" + id + ".565";
        unlink(p.c_str());
    }
    TEST_ASSERT(!cover_cache_has("card-04"));
    TEST_ASSERT(!cover_cache_has("card-05"));
    TEST_ASSERT(!cover_cache_has("card-06"));
    TEST_ASSERT(!cover_cache_has("card-12"));

    auto seriesList = app_state_build_series(true);
    TEST_ASSERT(seriesList.size() >= 4u);

    // 1. Open Series tab -> all left-list thumbnails & first series's books must load.
    host_touch_tap(48, 242);
    for (int i = 0; i < 60; i++) {
        pumpWithNet(40);
        bool allLoaded = true;
        for (const auto &s : seriesList) {
            if (!s.cards.empty() && !cover_cache_has(s.cards[0].id)) { allLoaded = false; break; }
        }
        for (const auto &c : seriesList[0].cards) {
            if (!cover_cache_has(c.id)) { allLoaded = false; break; }
        }
        if (allLoaded) break;
    }
    for (const auto &s : seriesList) {
        if (!s.cards.empty()) TEST_ASSERT(cover_cache_has(s.cards[0].id));
    }
    for (const auto &c : seriesList[0].cards) {
        TEST_ASSERT(cover_cache_has(c.id));
    }

    // 2. Tap 4th series row ("Wizarding World", row 3 -> x=240, y=246) -> all 3 books load from CDN & render.
    host_touch_tap(240, 246);
    for (int i = 0; i < 60; i++) {
        pumpWithNet(40);
        if (cover_cache_has("card-04") && cover_cache_has("card-05") && cover_cache_has("card-06")) {
            break;
        }
    }
    host_step_ms(80);
    TEST_ASSERT(cover_cache_has("card-04"));
    TEST_ASSERT(cover_cache_has("card-05"));
    TEST_ASSERT(cover_cache_has("card-06"));

    // Verify rendered pixels in right-pane tile 0 cover rect are decoded art (not solid placeholder).
    const uint16_t *fb = host_fb_data();
    std::set<uint16_t> colors;
    for (int y = 86; y < 210; y += 2) {
        for (int x = 440; x < 564; x += 2) {
            colors.insert(fb[y * BOARD_LCD_H_RES + x]);
        }
    }
    TEST_ASSERT(colors.size() > 2u);

    // 3. Open Authors tab -> all author thumbnails & selected author's books must load.
    auto authorsList = app_state_build_authors();
    TEST_ASSERT(!authorsList.empty());
    lvgl_port_lock(0);
    cover_cache_clear(ui_grid_detach_cover_dsc);
    lvgl_port_unlock();
    host_touch_tap(48, 332);
    for (int i = 0; i < 60; i++) {
        pumpWithNet(40);
        bool allLoaded = true;
        for (const auto &a : authorsList) {
            auto acards = app_state_cards_by_author(a.name);
            if (!acards.empty() && !cover_cache_has(acards[0]->id)) { allLoaded = false; break; }
        }
        auto selCards = app_state_cards_by_author(authorsList[0].name);
        for (const CardMeta *c : selCards) {
            if (!cover_cache_has(c->id)) { allLoaded = false; break; }
        }
        if (allLoaded) break;
    }
    for (const auto &a : authorsList) {
        auto acards = app_state_cards_by_author(a.name);
        if (!acards.empty()) TEST_ASSERT(cover_cache_has(acards[0]->id));
    }
    for (const CardMeta *c : app_state_cards_by_author(authorsList[0].name)) {
        TEST_ASSERT(cover_cache_has(c->id));
    }

    // 4. Open Home tab with cold RAM cache -> Favourite Series front & back covers must load.
    lvgl_port_lock(0);
    cover_cache_clear(ui_grid_detach_cover_dsc);
    lvgl_port_unlock();
    host_touch_tap(48, 62);
    size_t homeSeriesCount = std::min((size_t)4, seriesList.size());
    for (int i = 0; i < 60; i++) {
        pumpWithNet(40);
        bool allLoaded = true;
        for (size_t s = 0; s < homeSeriesCount; s++) {
            for (size_t k = 0; k < std::min((size_t)2, seriesList[s].cards.size()); k++) {
                if (!cover_cache_has(seriesList[s].cards[k].id)) { allLoaded = false; break; }
            }
            if (!allLoaded) break;
        }
        if (allLoaded) break;
    }
    for (size_t s = 0; s < homeSeriesCount; s++) {
        for (size_t k = 0; k < std::min((size_t)2, seriesList[s].cards.size()); k++) {
            TEST_ASSERT(cover_cache_has(seriesList[s].cards[k].id));
        }
    }

    // Restore default view for subsequent tests.
    lvgl_port_lock(0);
    g_app.currentSource.clear();
    g_app.currentAuthor.clear();
    g_app.currentSeries.clear();
    ui_grid_apply_view(0);
    ui_grid_show_tab(1);
    lvgl_port_unlock();
    pumpWithNet(100);
    return true;
}

static bool test_favorites_chapters_bedtime_dev_guard_and_delayed_ota_confirm() {
    // 1. Delayed OTA confirmation was verified at boot before idle tests ran;
    //    ensure it is confirmed now.
    TEST_ASSERT_EQ(host_ota_confirm_count(), 1);

    // 2. Favorite toggle inside Card Detail
    lvgl_port_lock(0);
    ui_grid_show_tab(1);
    ui_grid_go_to_page(0, -1);
    lvgl_port_unlock();
    host_step_ms(60);
    const CardMeta *first = app_state_visible_card(0);
    TEST_ASSERT(first != nullptr);
    std::string favId = first->id;

    host_touch_tap(186, 173);  // Open tile 0 detail
    pumpWithNet(200);
    TEST_ASSERT(ui_detail_is_open_for(favId));
    host_touch_tap(256, 47);   // Tap Favourite button
    host_step_ms(80);
    TEST_ASSERT(app_state_is_favorite(favId));
    host_touch_tap(92, 47);    // Back button
    host_step_ms(80);

    // Clean up favorite filter state
    lvgl_port_lock(0);
    g_app.currentSource = "favorites";
    ui_grid_apply_view(0);
    lvgl_port_unlock();
    host_step_ms(60);
    TEST_ASSERT_EQ(g_app.visibleCardIdx.size(), 1u);
    TEST_ASSERT_STR_EQ(app_state_visible_card(0)->id, favId);

    // 3. Chapter skip bar inside Now Playing modal
    g_app.nowPlayingId = "card-01";
    g_app.nowPlayingTitle = "The Gruffalo";
    g_app.nowPlayingChapterKey = "01";
    g_app.isPlaying = true;
    lvgl_port_lock(0);
    ui_grid_update_now_playing();
    lvgl_port_unlock();
    host_http_clear_calls();
    host_touch_tap(732, 562);  // Open Now Playing modal
    host_step_ms(120);
    host_touch_tap(894, 424);  // Next Chapter button (01 -> 02)
    pumpWithNet(200);
    TEST_ASSERT_STR_EQ(g_app.nowPlayingChapterKey, "02");
    host_touch_tap(414, 424);  // Prev Chapter button (02 -> 01)
    pumpWithNet(200);
    TEST_ASSERT_STR_EQ(g_app.nowPlayingChapterKey, "01");
    host_touch_tap(40, 300);   // Dismiss modal
    host_step_ms(80);

    // 4. Auto Bedtime override switches to Bedtime theme and restores day theme
    lvgl_port_lock(0);
    g_app.dayThemeId = theme::kThemeMidnight;
    g_app.themeId = theme::kThemeMidnight;
    g_app.bedtimeAutoEnabled = true;
    g_app.bedtimeStartHour = 19;
    g_app.bedtimeEndHour = 7;
    theme::set_theme(theme::kThemeMidnight);
    ui_eval_bedtime_for_hour(21);
    lvgl_port_unlock();
    host_step_ms(80);
    TEST_ASSERT(ui_is_bedtime_override_active());
    TEST_ASSERT_EQ(theme::current_id(), (int)theme::kThemeBedtime);

    lvgl_port_lock(0);
    ui_eval_bedtime_for_hour(10);
    lvgl_port_unlock();
    host_step_ms(80);
    TEST_ASSERT(!ui_is_bedtime_override_active());
    TEST_ASSERT_EQ(theme::current_id(), (int)theme::kThemeMidnight);

    // 5. Dev modal two-tap confirmation guard on Sign Out
    host_http_clear_calls();
    for (int i = 0; i < 5; i++) host_touch_tap(976, 30);
    host_step_ms(100);
    host_touch_tap(246, 374);  // First tap arms only (does NOT clear tokens!)
    host_step_ms(120);
    TEST_ASSERT(yotoAuthReady());
    host_touch_tap(240, 506);  // Close resets armed state
    host_step_ms(100);
    TEST_ASSERT(yotoAuthReady());

    // 6. OTA channel switch to Unstable
    bool sawUnstable = false;
    host_http_set_handler([&](const HttpCall &c) -> HttpResponse {
        if (c.url.find("unstable/manifest.json") != std::string::npos) {
            sawUnstable = true;
            return {200, "{\"version\":\"9.9.9-dev+abc1234\",\"builds\":[{\"chipFamily\":\"ESP32-P4\","
                         "\"parts\":[{\"path\":\"firmware/yoto_touch.bin?v=deadbeef\",\"offset\":131072}]}]}"};
        }
        if (c.url.find("stable/manifest.json") != std::string::npos) {
            return {200, "{\"version\":\"" YOTO_TOUCH_VERSION "\",\"builds\":[{\"chipFamily\":\"ESP32-P4\","
                         "\"parts\":[{\"path\":\"firmware/yoto_touch.bin?v=deadbeef\",\"offset\":131072}]}]}"};
        }
        return {404, ""};
    });
    for (int i = 0; i < 5; i++) host_touch_tap(976, 30);
    host_step_ms(100);
    host_touch_tap(246, 322);  // Check for Updates
    pumpWithNet(150);
    host_touch_tap(752, 174);  // Unstable channel toggle
    for (int i = 0; i < 40 && !sawUnstable; i++) pumpWithNet(40);
    TEST_ASSERT(sawUnstable);
    TEST_ASSERT_EQ((int)g_app.otaChannel, 1);
    host_touch_tap(290, 418);  // Close OTA modal
    host_step_ms(80);

    // Restore defaults
    g_app.otaChannel = 0;
    app_state_save_ota_channel();
    g_app.bedtimeAutoEnabled = false;
    app_state_toggle_favorite(favId);
    g_app.currentSource.clear();
    fixtures::installDefaultHttpMocks();
    host_ota_reset();
    return true;
}

int main() {
    if (!setupUiWithFixtures()) {
        fprintf(stderr, "Failed to setup UI test environment\n");
        return 1;
    }

    // Verify OTA rollback is NOT confirmed immediately at boot (< OTA_CONFIRM_DELAY_MS).
    if (host_ota_confirm_count() != 0) {
        fprintf(stderr, "FAIL: OTA confirmed prematurely at boot\n");
        return 1;
    }

    RUN_TEST(test_navigation_filters_and_az_rail);
    RUN_TEST(test_detail_view_play_and_now_playing);
    RUN_TEST(test_player_browse_and_dev_modals);
    RUN_TEST(test_series_authors_home_cover_loading);
    RUN_TEST(test_auth_qr_and_wake_touch_swallow);
    RUN_TEST(test_favorites_chapters_bedtime_dev_guard_and_delayed_ota_confirm);
    RUN_TEST(test_ota_update_modal);

    printf("test_ui: %d passed, %d failed\n",
           test_stats().passed, test_stats().failed);
    int rc = test_stats().failed == 0 ? 0 : 1;
    fflush(stdout);
    _exit(rc);
}
