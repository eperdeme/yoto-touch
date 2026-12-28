#pragma once
// Shared application state, NVS UI persistence, filter/sort engine, and
// thread-safe 32MB-PSRAM LRU cover cache.

#include <cstdint>
#include <functional>
#include <string>
#include <vector>
#include "lvgl.h"
#include "app/config.h"
#include "app/psram.h"
#include "storage/sd_cache.h"

struct AuthorInfo {
    std::string name;
    int count = 0;
};

struct SeriesInfo {
    std::string name;
    int count = 0;
};

struct SeriesDetail {
    std::string name;
    int count = 0;
    struct Card {
        std::string id;
        std::string title;
        int sequenceNumber = -1;
    };
    std::vector<Card> cards;
};

struct CachedCover {
    uint8_t *data = nullptr;      // 64-byte aligned PSRAM (THUMB_BYTES)
    lv_image_dsc_t dsc = {};
    uint32_t lastUsed = 0;
    uint32_t accentRgb = 0;
    bool hasAccent = false;
};

struct AppState {
    PsramVector<CardMeta> libraryCards;
    PsramVector<uint16_t> visibleCardIdx;
    std::vector<std::string> recentCardIds;
    std::vector<std::string> favoriteCardIds;

    std::string currentAuthor;
    std::string currentSeries;
    std::string currentSort = "title";  // title | title_desc | author | series
    std::string currentSource;          // "" | recent | new | creative | purchased | podcasts | favorites
    int currentPage = 0;
    int restorePage = 0;
    uint8_t brightness = BL_ACTIVE_DEFAULT;
    uint8_t themeId = 0;
    uint8_t dayThemeId = 0;
    bool bedtimeAutoEnabled = false;
    uint8_t bedtimeStartHour = 19;
    uint8_t bedtimeEndHour = 7;
    uint8_t bedtimeBrightness = 35;
    uint8_t otaChannel = 0;  // 0 = Stable, 1 = Unstable

    // Live player state (updated locally on play/pause/stop/vol and from API)
    std::string nowPlayingId;
    std::string nowPlayingTitle;
    std::string nowPlayingChapterKey;
    bool isPlaying = false;
    int volume = 50;
    int maxVolumeLimit = 100;
    bool maxVolumeKnown = false;
    int batteryLevel = -1;
    bool deviceOnline = true;
};

extern AppState g_app;

void app_state_init();
void app_state_lock();
void app_state_unlock();

// NVS persistence ("yoto_ui")
void app_state_load_ui();
void app_state_save_ui();
void app_state_save_brightness();
void app_state_save_theme();
void app_state_save_bedtime();
bool app_state_is_bedtime_hour(int hour, int startHour, int endHour);
void app_state_save_ota_channel();
const char *app_state_ota_manifest_url();
void app_state_remember_played(const std::string &cardId);
int  app_state_recent_rank(const std::string &cardId);
void app_state_save_favorites();
bool app_state_is_favorite(const std::string &cardId);
int  app_state_favorite_rank(const std::string &cardId);
bool app_state_toggle_favorite(const std::string &cardId);

// Library & view helpers
int  app_state_max_page();
void app_state_set_current_page(int page);
const CardMeta *app_state_visible_card(int pos);
const CardMeta *app_state_find_card(const std::string &cardId);
std::string app_state_title_for_id(const std::string &cardId);
void app_state_replace_library(std::vector<CardMeta> &&cards);
void app_state_apply_view(int targetPage);

bool app_state_is_creative(const CardMeta &c);
bool app_state_is_podcast(const CardMeta &c);

// Pure sorting & grouping helpers
std::string app_state_sort_key(const std::string &text);
bool app_state_natural_less(const std::string &a, const std::string &b);
char app_state_jump_letter(const std::string &text);
int  app_state_series_count(const std::string &series);
std::vector<const CardMeta *> app_state_cards_in_series(const std::string &series);
std::vector<const CardMeta *> app_state_cards_by_author(const std::string &author);

std::vector<AuthorInfo>   app_state_build_authors();
std::vector<SeriesDetail> app_state_build_series(bool expand);

// Thread-safe PSRAM LRU cover cache.
// Invariant: only the UI thread ever frees CachedCover entries (via
// cover_cache_evict() or cover_cache_clear()), so pointers returned while
// holding cover_cache_lock() remain valid as long as UI holds no stale refs
// after eviction.
void cover_cache_lock();
void cover_cache_unlock();

// Returns pointer to CachedCover (bumps LRU stamp), or nullptr if not cached.
// Caller must hold cover_cache_lock() or call from UI thread when no eviction runs.
const lv_image_dsc_t *cover_cache_get_dsc(const std::string &id);
bool cover_cache_has(const std::string &id);
uint32_t cover_cache_extract_accent_rgb565(const uint8_t *rgb565, int w, int h);
uint32_t cover_cache_get_accent(const std::string &id);

// Takes ownership of `alignedRgb565` (must be from psram_alloc_aligned64).
// If `id` is already present, frees `alignedRgb565` and keeps existing entry.
void cover_cache_insert(const std::string &id, uint8_t *alignedRgb565);

bool cover_cache_is_no_cover(const std::string &id);
void cover_cache_mark_no_cover(const std::string &id);
void cover_cache_clear_no_cover();

// UI-thread only: evicts oldest entries outside the [keepStart, keepEnd) window
// if resident count exceeds COVER_CACHE_MAX_RESIDENT. Calls `onBeforeFree(dsc)`
// before freeing so LVGL widgets and image cache drop references safely.
void cover_cache_evict(int keepStart, int keepEnd,
                       const std::function<void(const lv_image_dsc_t *)> &onBeforeFree);
void cover_cache_remove(const std::string &id,
                        const std::function<void(const lv_image_dsc_t *)> &onBeforeFree);
void cover_cache_clear(const std::function<void(const lv_image_dsc_t *)> &onBeforeFree);
size_t cover_cache_count();
