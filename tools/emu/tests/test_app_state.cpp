// test_app_state.cpp — Unit tests for library filtering, series sorting,
// NVS UI/recent-play persistence, and 240-entry PSRAM LRU cover eviction.
#include "test_harness.h"

#include <cstdio>
#include <string>
#include <vector>

#include "app/app_state.h"
#include "app/config.h"
#include "app/psram.h"
#include "host_runtime.h"

static void resetAppState() {
    host_runtime_reset();
    cover_cache_clear(nullptr);
    g_app = AppState();
    app_state_init();
}

static std::vector<CardMeta> sampleMetas() {
    std::vector<CardMeta> out;
    auto add = [&](const char *id, const char *title, const char *author,
                   const char *share, const char *playback, const char *series,
                   int seq, const char *added, const char *played) {
        CardMeta c;
        c.id = id;
        c.title = title;
        c.author = author;
        c.shareType = share;
        c.playbackType = playback;
        c.series = series;
        c.sequenceNumber = seq;
        c.addedAt = added;
        c.lastPlayedAt = played;
        out.push_back(std::move(c));
    };
    add("c1", "Zebra Book", "Alice", "yoto", "story", "Wild Series", 2, "2026-01-01", "");
    add("c2", "Alpha Book", "Alice", "yoto", "story", "Wild Series", 1, "2026-02-01", "");
    add("c3", "Mum's Story", "Mum", "myo", "story", "", -1, "2026-03-01", "2026-12-01");
    add("c4", "Daily Pod", "Host", "yoto", "podcast", "", -1, "2026-04-01", "");
    return out;
}

static bool test_filters_and_sorting() {
    resetAppState();
    app_state_replace_library(sampleMetas());

    // Default A-Z sort
    app_state_apply_view(0);
    TEST_ASSERT_EQ(g_app.visibleCardIdx.size(), 4u);
    TEST_ASSERT_STR_EQ(app_state_visible_card(0)->id, "c2");  // Alpha Book
    TEST_ASSERT_STR_EQ(app_state_visible_card(3)->id, "c1");  // Zebra Book

    // Creative filter
    g_app.currentSource = "creative";
    app_state_apply_view(0);
    TEST_ASSERT_EQ(g_app.visibleCardIdx.size(), 1u);
    TEST_ASSERT_STR_EQ(app_state_visible_card(0)->id, "c3");

    // Podcasts filter
    g_app.currentSource = "podcasts";
    app_state_apply_view(0);
    TEST_ASSERT_EQ(g_app.visibleCardIdx.size(), 1u);
    TEST_ASSERT_STR_EQ(app_state_visible_card(0)->id, "c4");

    // Series sequence order (#1 before #2 even if Zebra < Alpha inverted)
    g_app.currentSource.clear();
    g_app.currentSeries = "Wild Series";
    app_state_apply_view(0);
    TEST_ASSERT_EQ(g_app.visibleCardIdx.size(), 2u);
    TEST_ASSERT_STR_EQ(app_state_visible_card(0)->id, "c2");  // #1
    TEST_ASSERT_STR_EQ(app_state_visible_card(1)->id, "c1");  // #2

    // Empty "recent" falls back to all cards
    g_app.currentSeries.clear();
    g_app.currentSource = "recent";
    g_app.recentCardIds.clear();
    g_app.libraryCards[2].lastPlayedAt.clear();
    app_state_apply_view(0);
    TEST_ASSERT_STR_EQ(g_app.currentSource, "");
    TEST_ASSERT_EQ(g_app.visibleCardIdx.size(), 4u);
    return true;
}

static bool test_recent_history_and_nvs_persistence() {
    resetAppState();
    app_state_replace_library(sampleMetas());

    for (int i = 0; i < 55; i++) {
        char id[16];
        snprintf(id, sizeof(id), "hist-%02d", i);
        app_state_remember_played(id);
    }
    TEST_ASSERT_EQ(g_app.recentCardIds.size(), (size_t)RECENT_HISTORY_LIMIT);
    TEST_ASSERT_STR_EQ(g_app.recentCardIds[0], "hist-54");

    // Replaying an earlier card moves it to index 0 without duplicating.
    app_state_remember_played("hist-40");
    TEST_ASSERT_STR_EQ(g_app.recentCardIds[0], "hist-40");
    TEST_ASSERT_EQ(g_app.recentCardIds.size(), (size_t)RECENT_HISTORY_LIMIT);

    g_app.brightness = 72;
    app_state_save_brightness();
    g_app.themeId = 1;
    app_state_save_theme();
    g_app.currentPage = 2;
    app_state_save_ui();

    // Reload UI state into fresh AppState.
    g_app = AppState();
    app_state_init();
    TEST_ASSERT_EQ(g_app.brightness, 72);
    TEST_ASSERT_EQ(g_app.themeId, 1);
    TEST_ASSERT_STR_EQ(g_app.recentCardIds[0], "hist-40");
    // Kid-first landing picks "recent" page 0 when recent history exists.
    TEST_ASSERT_STR_EQ(g_app.currentSource, "recent");
    TEST_ASSERT_EQ(g_app.restorePage, 0);
    return true;
}

static bool test_lru_cover_cache_eviction() {
    resetAppState();

    std::vector<CardMeta> cards;
    for (int i = 0; i < 260; i++) {
        CardMeta c;
        char id[16], title[32];
        snprintf(id, sizeof(id), "card-%03d", i);
        snprintf(title, sizeof(title), "Title %03d", i);
        c.id = id;
        c.title = title;
        cards.push_back(std::move(c));
    }
    app_state_replace_library(std::move(cards));
    app_state_apply_view(0);

    for (int i = 0; i < 260; i++) {
        uint8_t *buf = psram_alloc_aligned64(THUMB_BYTES);
        TEST_ASSERT(buf != nullptr);
        buf[0] = (uint8_t)(i & 0xFF);
        cover_cache_insert(g_app.libraryCards[i].id, buf);
    }
    TEST_ASSERT_EQ(cover_cache_count(), 260u);

    // Protect "card-000" via keep window [0, 10) and "card-020" via nowPlayingId,
    // and touch "card-015" via get_dsc so it isn't the oldest evicted.
    g_app.nowPlayingId = "card-020";
    TEST_ASSERT(cover_cache_get_dsc("card-015") != nullptr);

    int freedCount = 0;
    bool allDscValid = true;
    cover_cache_evict(0, 10, [&](const lv_image_dsc_t *dsc) {
        if (!dsc) allDscValid = false;
        freedCount++;
    });
    TEST_ASSERT(allDscValid);

    TEST_ASSERT_EQ(freedCount, 260 - COVER_CACHE_MAX_RESIDENT);
    TEST_ASSERT_EQ(cover_cache_count(), (size_t)COVER_CACHE_MAX_RESIDENT);
    TEST_ASSERT(cover_cache_has("card-000"));  // keep window
    TEST_ASSERT(cover_cache_has("card-020"));  // nowPlayingId
    TEST_ASSERT(cover_cache_has("card-015"));  // recently touched
    TEST_ASSERT(!cover_cache_has("card-010")); // oldest outside keep window -> evicted

    cover_cache_clear(nullptr);
    TEST_ASSERT_EQ(cover_cache_count(), 0u);
    return true;
}

static bool test_natural_sort_and_case_insensitive_grouping() {
    resetAppState();

    // Natural sort, leading article stripping, and case-insensitive series/author grouping
    std::vector<CardMeta> cards;
    auto mk = [&](const char *id, const char *title, const char *author,
                  const char *series, int seq) {
        CardMeta c;
        c.id = id;
        c.title = title;
        c.author = author;
        c.series = series;
        c.sequenceNumber = seq;
        cards.push_back(std::move(c));
    };
    mk("n1", "Harry Potter 10", "J.K. Rowling", "Harry Potter", 10);
    mk("n2", "Harry Potter 2",  "j.k. rowling ", "harry potter ", 2);
    mk("n3", "The Gruffalo",    "Julia Donaldson", "", -1);
    mk("n4", "A Bear Hunt",     "Michael Rosen", "", -1);
    app_state_replace_library(std::move(cards));

    TEST_ASSERT_EQ(app_state_jump_letter("The Gruffalo"), 'G');
    TEST_ASSERT_EQ(app_state_jump_letter("A Bear Hunt"), 'B');
    TEST_ASSERT(app_state_natural_less("Harry Potter 2", "Harry Potter 10"));

    // Title sort strips "A"/"The" and uses natural numeric ordering.
    g_app.currentSort = "title";
    app_state_apply_view(0);
    TEST_ASSERT_STR_EQ(app_state_visible_card(0)->id, "n4");  // "Bear Hunt"
    TEST_ASSERT_STR_EQ(app_state_visible_card(1)->id, "n3");  // "Gruffalo"
    TEST_ASSERT_STR_EQ(app_state_visible_card(2)->id, "n2");  // "Harry Potter 2"
    TEST_ASSERT_STR_EQ(app_state_visible_card(3)->id, "n1");  // "Harry Potter 10"

    // Series & Authors builders merge case/whitespace variants cleanly.
    auto authors = app_state_build_authors();
    TEST_ASSERT_EQ(authors.size(), 3u);
    auto series = app_state_build_series(true);
    TEST_ASSERT_EQ(series.size(), 1u);
    TEST_ASSERT_EQ(series[0].count, 2);
    TEST_ASSERT_STR_EQ(series[0].cards[0].id, "n2");  // #2 before #10
    TEST_ASSERT_STR_EQ(series[0].cards[1].id, "n1");

    // "series" sort keeps series cards grouped together cleanly.
    g_app.currentSort = "series";
    app_state_apply_view(0);
    TEST_ASSERT_STR_EQ(app_state_visible_card(2)->id, "n2");
    TEST_ASSERT_STR_EQ(app_state_visible_card(3)->id, "n1");
    return true;
}

static bool test_dominant_accent_extraction() {
    resetAppState();
    uint8_t *buf = psram_alloc_aligned64(THUMB_BYTES);
    TEST_ASSERT(buf != nullptr);

    // Fill letterbox border with near-black and center 80x80 with vivid orange-amber RGB565
    // R=240 (30<<11), G=140 (35<<5), B=24 (3) -> 0xF463
    uint16_t amber = (uint16_t)((30 << 11) | (35 << 5) | 3);
    uint16_t dark  = (uint16_t)((1 << 11) | (2 << 5) | 1);
    for (int y = 0; y < THUMB_SIZE; y++) {
        for (int x = 0; x < THUMB_SIZE; x++) {
            bool inside = (x >= 40 && x < 120 && y >= 40 && y < 120);
            uint16_t px = inside ? amber : dark;
            size_t idx = ((size_t)y * THUMB_SIZE + (size_t)x) * 2;
            buf[idx]     = (uint8_t)(px & 0xFF);
            buf[idx + 1] = (uint8_t)(px >> 8);
        }
    }

    cover_cache_insert("accent-card", buf);
    uint32_t acc = cover_cache_get_accent("accent-card");
    TEST_ASSERT(acc != 0);
    int r = (int)((acc >> 16) & 0xFF);
    int g = (int)((acc >> 8) & 0xFF);
    int b = (int)(acc & 0xFF);
    TEST_ASSERT(r > 210 && g > 110 && g < 180 && b < 50);

    cover_cache_clear(nullptr);
    return true;
}

static bool test_favorites_bedtime_and_ota_channel() {
    resetAppState();
    app_state_replace_library(sampleMetas());

    // Favorites toggle + ordering + limit + NVS persistence
    TEST_ASSERT(!app_state_is_favorite("c1"));
    TEST_ASSERT(app_state_toggle_favorite("c1"));
    TEST_ASSERT(app_state_toggle_favorite("c3"));
    TEST_ASSERT(app_state_is_favorite("c1"));
    TEST_ASSERT(app_state_is_favorite("c3"));
    TEST_ASSERT_STR_EQ(g_app.favoriteCardIds[0], "c3");
    TEST_ASSERT_STR_EQ(g_app.favoriteCardIds[1], "c1");

    g_app.currentSource = "favorites";
    app_state_apply_view(0);
    TEST_ASSERT_EQ(g_app.visibleCardIdx.size(), 2u);
    TEST_ASSERT_STR_EQ(app_state_visible_card(0)->id, "c3");
    TEST_ASSERT_STR_EQ(app_state_visible_card(1)->id, "c1");

    TEST_ASSERT(!app_state_toggle_favorite("c3"));
    TEST_ASSERT(!app_state_is_favorite("c3"));

    for (int i = 0; i < 20; i++) {
        app_state_toggle_favorite("fav-" + std::to_string(i));
    }
    TEST_ASSERT_EQ(g_app.favoriteCardIds.size(), (size_t)FAVORITES_LIMIT);

    // Bedtime hour wrap logic
    TEST_ASSERT(app_state_is_bedtime_hour(19, 19, 7));
    TEST_ASSERT(app_state_is_bedtime_hour(23, 19, 7));
    TEST_ASSERT(app_state_is_bedtime_hour(0, 19, 7));
    TEST_ASSERT(app_state_is_bedtime_hour(6, 19, 7));
    TEST_ASSERT(!app_state_is_bedtime_hour(7, 19, 7));
    TEST_ASSERT(!app_state_is_bedtime_hour(12, 19, 7));
    TEST_ASSERT(app_state_is_bedtime_hour(14, 13, 15));
    TEST_ASSERT(!app_state_is_bedtime_hour(15, 13, 15));
    TEST_ASSERT(!app_state_is_bedtime_hour(10, 10, 10));

    // Persist bedtime, dayThemeId, and OTA channel
    g_app.bedtimeAutoEnabled = true;
    g_app.bedtimeStartHour = 20;
    g_app.bedtimeEndHour = 8;
    g_app.bedtimeBrightness = 25;
    g_app.dayThemeId = 5;
    g_app.themeId = 3;
    app_state_save_theme();
    app_state_save_bedtime();
    g_app.otaChannel = 1;
    app_state_save_ota_channel();
    TEST_ASSERT_STR_EQ(app_state_ota_manifest_url(), YOTO_OTA_UNSTABLE_MANIFEST_URL);

    // Thread-safe page setter clamp
    app_state_set_current_page(99);
    TEST_ASSERT_EQ(g_app.currentPage, 0);
    app_state_set_current_page(-5);
    TEST_ASSERT_EQ(g_app.currentPage, 0);

    // Reload from NVS
    g_app = AppState();
    app_state_init();
    TEST_ASSERT(g_app.bedtimeAutoEnabled);
    TEST_ASSERT_EQ(g_app.bedtimeStartHour, 20);
    TEST_ASSERT_EQ(g_app.bedtimeEndHour, 8);
    TEST_ASSERT_EQ(g_app.bedtimeBrightness, 25);
    TEST_ASSERT_EQ(g_app.dayThemeId, 5);
    TEST_ASSERT_EQ(g_app.themeId, 3);
    TEST_ASSERT_EQ(g_app.otaChannel, 1);
    TEST_ASSERT_EQ(g_app.favoriteCardIds.size(), (size_t)FAVORITES_LIMIT);
    TEST_ASSERT_STR_EQ(app_state_ota_manifest_url(), YOTO_OTA_UNSTABLE_MANIFEST_URL);

    // Cover single-item remove
    uint8_t *buf = psram_alloc_aligned64(THUMB_BYTES);
    TEST_ASSERT(buf != nullptr);
    cover_cache_insert("rm-1", buf);
    TEST_ASSERT(cover_cache_has("rm-1"));
    bool detached = false;
    cover_cache_remove("rm-1", [&](const lv_image_dsc_t *d) { detached = (d != nullptr); });
    TEST_ASSERT(detached);
    TEST_ASSERT(!cover_cache_has("rm-1"));
    return true;
}

int main() {
    RUN_TEST(test_filters_and_sorting);
    RUN_TEST(test_recent_history_and_nvs_persistence);
    RUN_TEST(test_lru_cover_cache_eviction);
    RUN_TEST(test_natural_sort_and_case_insensitive_grouping);
    RUN_TEST(test_dominant_accent_extraction);
    RUN_TEST(test_favorites_bedtime_and_ota_channel);

    printf("test_app_state: %d passed, %d failed\n",
           test_stats().passed, test_stats().failed);
    return test_stats().failed == 0 ? 0 : 1;
}
