// app_state.cpp — NVS persistence, library filtering/sorting, PSRAM LRU cover cache.
#include "app_state.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <map>
#include <set>
#include <unordered_map>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "nvs.h"

static const char *TAG = "app_state";
static const char *kUiNvsNs = "yoto_ui";

AppState g_app;

static SemaphoreHandle_t s_coverMtx = nullptr;
static SemaphoreHandle_t s_stateMtx = nullptr;
static std::unordered_map<std::string, CachedCover *> s_coverCache;
static std::set<std::string> s_noCoverIds;
static uint32_t s_lruClock = 1;

struct SavedUiSnapshot {
    bool valid = false;
    std::string sort;
    std::string author;
    std::string series;
    std::string source;
    int32_t page = 0;
};
static SavedUiSnapshot s_lastSavedUi;

static std::string nvsGetStr(nvs_handle_t h, const char *key, const char *def = "") {
    size_t len = 0;
    if (nvs_get_str(h, key, nullptr, &len) != ESP_OK || len == 0) return def;
    std::string out(len, '\0');
    if (nvs_get_str(h, key, &out[0], &len) != ESP_OK) return def;
    if (!out.empty() && out.back() == '\0') out.pop_back();
    return out;
}

static void parseIdList(const std::string &raw, std::vector<std::string> &out, int limit) {
    out.clear();
    size_t start = 0;
    while (start < raw.size() && (int)out.size() < limit) {
        size_t end = raw.find('\n', start);
        if (end == std::string::npos) end = raw.size();
        std::string id = raw.substr(start, end - start);
        while (!id.empty() && (id.back() == '\r' || id.back() == ' ')) id.pop_back();
        if (!id.empty() && std::find(out.begin(), out.end(), id) == out.end()) {
            out.push_back(std::move(id));
        }
        start = end + 1;
    }
}

static void saveIdList(const char *key, const std::vector<std::string> &ids) {
    nvs_handle_t h;
    if (nvs_open(kUiNvsNs, NVS_READWRITE, &h) != ESP_OK) return;
    std::string raw;
    for (const auto &id : ids) {
        raw += id;
        raw += '\n';
    }
    nvs_set_str(h, key, raw.c_str());
    nvs_commit(h);
    nvs_close(h);
}

static void parseRecentHistory(const std::string &raw) {
    parseIdList(raw, g_app.recentCardIds, RECENT_HISTORY_LIMIT);
}

static void saveRecentHistory() {
    saveIdList("recent", g_app.recentCardIds);
}

void app_state_init() {
    if (!s_coverMtx) s_coverMtx = xSemaphoreCreateMutex();
    if (!s_stateMtx) s_stateMtx = xSemaphoreCreateMutex();
    s_lastSavedUi = SavedUiSnapshot{};
    app_state_load_ui();
}

void app_state_lock() {
    if (!s_stateMtx) s_stateMtx = xSemaphoreCreateMutex();
    xSemaphoreTake(s_stateMtx, portMAX_DELAY);
}

void app_state_unlock() {
    if (s_stateMtx) xSemaphoreGive(s_stateMtx);
}

void app_state_load_ui() {
    nvs_handle_t h;
    if (nvs_open(kUiNvsNs, NVS_READONLY, &h) != ESP_OK) return;
    g_app.currentSort   = nvsGetStr(h, "sort", "title");
    g_app.currentAuthor = nvsGetStr(h, "author", "");
    g_app.currentSeries = nvsGetStr(h, "series", "");
    g_app.currentSource = nvsGetStr(h, "source", "");
    parseRecentHistory(nvsGetStr(h, "recent", ""));
    parseIdList(nvsGetStr(h, "favorites", ""), g_app.favoriteCardIds, FAVORITES_LIMIT);
    int32_t pg = 0;
    if (nvs_get_i32(h, "page", &pg) == ESP_OK && pg >= 0) {
        g_app.restorePage = (int)pg;
    }
    uint8_t bl = BL_ACTIVE_DEFAULT;
    if (nvs_get_u8(h, "bl_pct", &bl) == ESP_OK && bl >= 10 && bl <= 100) {
        g_app.brightness = bl;
    }
    uint8_t th = 0;
    if (nvs_get_u8(h, "theme", &th) == ESP_OK && th < 6) {
        g_app.themeId = th;
    } else {
        g_app.themeId = 0;
    }
    uint8_t dth = g_app.themeId;
    if (nvs_get_u8(h, "day_theme", &dth) == ESP_OK && dth < 6) {
        g_app.dayThemeId = dth;
    } else {
        g_app.dayThemeId = g_app.themeId;
    }
    uint8_t btEn = 0;
    if (nvs_get_u8(h, "bt_en", &btEn) == ESP_OK) {
        g_app.bedtimeAutoEnabled = (btEn != 0);
    }
    uint8_t btStart = 19;
    if (nvs_get_u8(h, "bt_start", &btStart) == ESP_OK && btStart < 24) {
        g_app.bedtimeStartHour = btStart;
    }
    uint8_t btEnd = 7;
    if (nvs_get_u8(h, "bt_end", &btEnd) == ESP_OK && btEnd < 24) {
        g_app.bedtimeEndHour = btEnd;
    }
    uint8_t btBl = 35;
    if (nvs_get_u8(h, "bt_bl", &btBl) == ESP_OK && btBl >= 10 && btBl <= 100) {
        g_app.bedtimeBrightness = btBl;
    }
    uint8_t otaCh = 0;
    if (nvs_get_u8(h, "ota_ch", &otaCh) == ESP_OK && otaCh <= 1) {
        g_app.otaChannel = otaCh;
    }
    nvs_close(h);

    s_lastSavedUi.valid = true;
    s_lastSavedUi.sort = g_app.currentSort;
    s_lastSavedUi.author = g_app.currentAuthor;
    s_lastSavedUi.series = g_app.currentSeries;
    s_lastSavedUi.source = g_app.currentSource;
    s_lastSavedUi.page = (int32_t)g_app.restorePage;

    // Kid-first landing: if there is play history, open on Recent shelf.
    if (!g_app.recentCardIds.empty()) {
        g_app.currentSource = "recent";
        g_app.restorePage = 0;
    }
}

void app_state_save_ui() {
    int32_t pg = (int32_t)g_app.currentPage;
    if (s_lastSavedUi.valid &&
        s_lastSavedUi.sort == g_app.currentSort &&
        s_lastSavedUi.author == g_app.currentAuthor &&
        s_lastSavedUi.series == g_app.currentSeries &&
        s_lastSavedUi.source == g_app.currentSource &&
        s_lastSavedUi.page == pg) {
        return;
    }

    nvs_handle_t h;
    if (nvs_open(kUiNvsNs, NVS_READWRITE, &h) != ESP_OK) return;
    if (!s_lastSavedUi.valid || s_lastSavedUi.sort != g_app.currentSort)
        nvs_set_str(h, "sort", g_app.currentSort.c_str());
    if (!s_lastSavedUi.valid || s_lastSavedUi.author != g_app.currentAuthor)
        nvs_set_str(h, "author", g_app.currentAuthor.c_str());
    if (!s_lastSavedUi.valid || s_lastSavedUi.series != g_app.currentSeries)
        nvs_set_str(h, "series", g_app.currentSeries.c_str());
    if (!s_lastSavedUi.valid || s_lastSavedUi.source != g_app.currentSource)
        nvs_set_str(h, "source", g_app.currentSource.c_str());
    if (!s_lastSavedUi.valid || s_lastSavedUi.page != pg)
        nvs_set_i32(h, "page", pg);
    nvs_commit(h);
    nvs_close(h);

    s_lastSavedUi.valid = true;
    s_lastSavedUi.sort = g_app.currentSort;
    s_lastSavedUi.author = g_app.currentAuthor;
    s_lastSavedUi.series = g_app.currentSeries;
    s_lastSavedUi.source = g_app.currentSource;
    s_lastSavedUi.page = pg;
}

void app_state_save_brightness() {
    nvs_handle_t h;
    if (nvs_open(kUiNvsNs, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u8(h, "bl_pct", g_app.brightness);
    nvs_commit(h);
    nvs_close(h);
}

void app_state_save_theme() {
    nvs_handle_t h;
    if (nvs_open(kUiNvsNs, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u8(h, "theme", g_app.themeId);
    nvs_set_u8(h, "day_theme", g_app.dayThemeId);
    nvs_commit(h);
    nvs_close(h);
}

void app_state_save_bedtime() {
    nvs_handle_t h;
    if (nvs_open(kUiNvsNs, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u8(h, "bt_en", g_app.bedtimeAutoEnabled ? 1 : 0);
    nvs_set_u8(h, "bt_start", g_app.bedtimeStartHour);
    nvs_set_u8(h, "bt_end", g_app.bedtimeEndHour);
    nvs_set_u8(h, "bt_bl", g_app.bedtimeBrightness);
    nvs_commit(h);
    nvs_close(h);
}

bool app_state_is_bedtime_hour(int hour, int startHour, int endHour) {
    if (hour < 0 || hour >= 24 || startHour < 0 || startHour >= 24 ||
        endHour < 0 || endHour >= 24) {
        return false;
    }
    if (startHour == endHour) return false;
    if (startHour < endHour) {
        return hour >= startHour && hour < endHour;
    }
    return hour >= startHour || hour < endHour;
}

void app_state_save_ota_channel() {
    nvs_handle_t h;
    if (nvs_open(kUiNvsNs, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u8(h, "ota_ch", g_app.otaChannel <= 1 ? g_app.otaChannel : 0);
    nvs_commit(h);
    nvs_close(h);
}

const char *app_state_ota_manifest_url() {
    return (g_app.otaChannel == 1)
               ? YOTO_OTA_UNSTABLE_MANIFEST_URL
               : YOTO_OTA_MANIFEST_URL;
}

int app_state_favorite_rank(const std::string &cardId) {
    for (int i = 0; i < (int)g_app.favoriteCardIds.size(); i++) {
        if (g_app.favoriteCardIds[i] == cardId) return i;
    }
    return -1;
}

bool app_state_is_favorite(const std::string &cardId) {
    return app_state_favorite_rank(cardId) >= 0;
}

void app_state_save_favorites() {
    saveIdList("favorites", g_app.favoriteCardIds);
}

bool app_state_toggle_favorite(const std::string &cardId) {
    if (cardId.empty()) return false;
    auto it = std::find(g_app.favoriteCardIds.begin(), g_app.favoriteCardIds.end(), cardId);
    bool pinned = false;
    if (it != g_app.favoriteCardIds.end()) {
        g_app.favoriteCardIds.erase(it);
        pinned = false;
    } else {
        g_app.favoriteCardIds.insert(g_app.favoriteCardIds.begin(), cardId);
        if ((int)g_app.favoriteCardIds.size() > FAVORITES_LIMIT) {
            g_app.favoriteCardIds.resize(FAVORITES_LIMIT);
        }
        pinned = true;
    }
    app_state_save_favorites();
    return pinned;
}

int app_state_recent_rank(const std::string &cardId) {
    for (int i = 0; i < (int)g_app.recentCardIds.size(); i++) {
        if (g_app.recentCardIds[i] == cardId) return i;
    }
    return -1;
}

void app_state_remember_played(const std::string &cardId) {
    if (cardId.empty()) return;
    for (auto it = g_app.recentCardIds.begin(); it != g_app.recentCardIds.end(); ) {
        if (*it == cardId) it = g_app.recentCardIds.erase(it);
        else ++it;
    }
    g_app.recentCardIds.insert(g_app.recentCardIds.begin(), cardId);
    if ((int)g_app.recentCardIds.size() > RECENT_HISTORY_LIMIT) {
        g_app.recentCardIds.resize(RECENT_HISTORY_LIMIT);
    }
    saveRecentHistory();
}

int app_state_max_page() {
    int total = (int)g_app.visibleCardIdx.size();
    int pages = (total + PAGE_SIZE - 1) / PAGE_SIZE;
    return pages > 0 ? pages : 1;
}

void app_state_set_current_page(int page) {
    app_state_lock();
    int maxP = app_state_max_page();
    g_app.currentPage = std::max(0, std::min(page, maxP - 1));
    app_state_unlock();
}

const CardMeta *app_state_visible_card(int pos) {
    if (pos < 0 || pos >= (int)g_app.visibleCardIdx.size()) return nullptr;
    uint16_t idx = g_app.visibleCardIdx[pos];
    if (idx >= g_app.libraryCards.size()) return nullptr;
    return &g_app.libraryCards[idx];
}

const CardMeta *app_state_find_card(const std::string &cardId) {
    for (const auto &c : g_app.libraryCards) {
        if (c.id == cardId) return &c;
    }
    return nullptr;
}

std::string app_state_title_for_id(const std::string &cardId) {
    const CardMeta *c = app_state_find_card(cardId);
    return c ? c->title : "";
}

bool app_state_is_creative(const CardMeta &c) {
    return c.shareType == "myo" || c.shareType.empty();
}

bool app_state_is_podcast(const CardMeta &c) {
    return c.playbackType.find("podcast") != std::string::npos;
}

static bool matchesSource(const CardMeta &c) {
    const std::string &src = g_app.currentSource;
    if (src == "creative")  return app_state_is_creative(c);
    if (src == "purchased") return !app_state_is_creative(c);
    if (src == "podcasts")  return app_state_is_podcast(c);
    if (src == "recent")    return app_state_recent_rank(c.id) >= 0 || !c.lastPlayedAt.empty();
    if (src == "favorites") return app_state_is_favorite(c.id);
    if (src == "new")       return !c.addedAt.empty();
    return true;
}

static std::string trimLowerKey(const std::string &s) {
    size_t start = 0;
    while (start < s.size() && std::isspace((unsigned char)s[start])) start++;
    size_t end = s.size();
    while (end > start && std::isspace((unsigned char)s[end - 1])) end--;
    std::string out;
    out.reserve(end - start);
    for (size_t i = start; i < end; i++) {
        out += (char)std::tolower((unsigned char)s[i]);
    }
    return out;
}

static bool equalsIgnoreCaseTrimmed(const std::string &a, const std::string &b) {
    return trimLowerKey(a) == trimLowerKey(b);
}

std::string app_state_sort_key(const std::string &text) {
    size_t start = 0;
    while (start < text.size() && std::isspace((unsigned char)text[start])) start++;
    size_t end = text.size();
    while (end > start && std::isspace((unsigned char)text[end - 1])) end--;
    if (end <= start) return "";
    std::string s = text.substr(start, end - start);
    auto startsWithArticle = [&](const char *art, size_t len) -> bool {
        if (s.size() <= len) return false;
        for (size_t i = 0; i < len; i++) {
            if (std::tolower((unsigned char)s[i]) != art[i]) return false;
        }
        return true;
    };
    if (startsWithArticle("the ", 4)) return s.substr(4);
    if (startsWithArticle("an ", 3))  return s.substr(3);
    if (startsWithArticle("a ", 2))   return s.substr(2);
    return s;
}

bool app_state_natural_less(const std::string &a, const std::string &b) {
    size_t ia = 0, ib = 0;
    while (ia < a.size() && ib < b.size()) {
        unsigned char ca = (unsigned char)a[ia];
        unsigned char cb = (unsigned char)b[ib];
        if (std::isdigit(ca) && std::isdigit(cb)) {
            uint64_t na = 0, nb = 0;
            size_t da = 0, db = 0;
            while (ia < a.size() && std::isdigit((unsigned char)a[ia])) {
                if (na < (UINT64_MAX - 9) / 10) na = na * 10 + (uint64_t)(a[ia] - '0');
                ia++;
                da++;
            }
            while (ib < b.size() && std::isdigit((unsigned char)b[ib])) {
                if (nb < (UINT64_MAX - 9) / 10) nb = nb * 10 + (uint64_t)(b[ib] - '0');
                ib++;
                db++;
            }
            if (na != nb) return na < nb;
            if (da != db) return da < db;
            continue;
        }
        unsigned char la = (unsigned char)std::tolower(ca);
        unsigned char lb = (unsigned char)std::tolower(cb);
        if (la != lb) return la < lb;
        ia++;
        ib++;
    }
    return ia == a.size() && ib < b.size();
}

char app_state_jump_letter(const std::string &text) {
    std::string k = app_state_sort_key(text);
    for (char ch : k) {
        if (std::isalpha((unsigned char)ch)) {
            return (char)std::toupper((unsigned char)ch);
        }
        if (std::isalnum((unsigned char)ch)) break;
    }
    return '#';
}

static bool cardComesBeforeInSeries(const CardMeta &a, const CardMeta &b) {
    const bool aNum = a.sequenceNumber > 0;
    const bool bNum = b.sequenceNumber > 0;
    if (aNum && bNum && a.sequenceNumber != b.sequenceNumber) {
        return a.sequenceNumber < b.sequenceNumber;
    }
    if (aNum != bNum) return aNum;
    if (a.title != b.title) return app_state_natural_less(a.title, b.title);
    return a.id < b.id;
}

int app_state_series_count(const std::string &series) {
    std::string key = trimLowerKey(series);
    if (key.empty()) return 0;
    int cnt = 0;
    for (const auto &c : g_app.libraryCards) {
        if (trimLowerKey(c.series) == key) cnt++;
    }
    return cnt;
}

std::vector<const CardMeta *> app_state_cards_in_series(const std::string &series) {
    std::vector<const CardMeta *> out;
    std::string key = trimLowerKey(series);
    if (key.empty()) return out;
    for (const auto &c : g_app.libraryCards) {
        if (trimLowerKey(c.series) == key) out.push_back(&c);
    }
    std::sort(out.begin(), out.end(), [](const CardMeta *a, const CardMeta *b) {
        return cardComesBeforeInSeries(*a, *b);
    });
    return out;
}

std::vector<const CardMeta *> app_state_cards_by_author(const std::string &author) {
    std::vector<const CardMeta *> out;
    std::string key = trimLowerKey(author);
    if (key.empty()) return out;
    for (const auto &c : g_app.libraryCards) {
        if (trimLowerKey(c.author) == key) out.push_back(&c);
    }
    std::sort(out.begin(), out.end(), [](const CardMeta *a, const CardMeta *b) {
        std::string sa = trimLowerKey(a->series);
        std::string sb = trimLowerKey(b->series);
        if (!sa.empty() && sa == sb) return cardComesBeforeInSeries(*a, *b);
        return app_state_natural_less(app_state_sort_key(a->title), app_state_sort_key(b->title));
    });
    return out;
}

void app_state_replace_library(std::vector<CardMeta> &&cards) {
    app_state_lock();
    g_app.libraryCards.clear();
    g_app.libraryCards.reserve(cards.size());
    for (auto &c : cards) {
        g_app.libraryCards.push_back(std::move(c));
    }
    app_state_unlock();
    cover_cache_clear_no_cover();
}

void app_state_apply_view(int targetPage) {
    app_state_lock();
    auto buildVisible = [&]() {
        g_app.visibleCardIdx.clear();
        g_app.visibleCardIdx.reserve(g_app.libraryCards.size());
        for (int i = 0; i < (int)g_app.libraryCards.size(); i++) {
            const CardMeta &card = g_app.libraryCards[i];
            if (!matchesSource(card)) continue;
            if (!g_app.currentAuthor.empty() && !equalsIgnoreCaseTrimmed(card.author, g_app.currentAuthor)) continue;
            if (!g_app.currentSeries.empty() && !equalsIgnoreCaseTrimmed(card.series, g_app.currentSeries)) continue;
            g_app.visibleCardIdx.push_back((uint16_t)i);
        }
    };
    buildVisible();

    if (g_app.currentSource == "recent" && g_app.visibleCardIdx.empty()) {
        g_app.currentSource.clear();
        buildVisible();
    }

    if (g_app.currentSource == "recent") {
        std::sort(g_app.visibleCardIdx.begin(), g_app.visibleCardIdx.end(),
            [](uint16_t a, uint16_t b) {
                const CardMeta &ca = g_app.libraryCards[a];
                const CardMeta &cb = g_app.libraryCards[b];
                int ra = app_state_recent_rank(ca.id);
                int rb = app_state_recent_rank(cb.id);
                if ((ra >= 0) != (rb >= 0)) return ra >= 0;
                if (ra >= 0 && rb >= 0 && ra != rb) return ra < rb;
                if (ca.lastPlayedAt != cb.lastPlayedAt) return ca.lastPlayedAt > cb.lastPlayedAt;
                return app_state_natural_less(app_state_sort_key(ca.title), app_state_sort_key(cb.title));
            });
    } else if (g_app.currentSource == "favorites") {
        std::sort(g_app.visibleCardIdx.begin(), g_app.visibleCardIdx.end(),
            [](uint16_t a, uint16_t b) {
                int ra = app_state_favorite_rank(g_app.libraryCards[a].id);
                int rb = app_state_favorite_rank(g_app.libraryCards[b].id);
                if (ra != rb) return ra < rb;
                return app_state_natural_less(app_state_sort_key(g_app.libraryCards[a].title),
                                              app_state_sort_key(g_app.libraryCards[b].title));
            });
    } else if (g_app.currentSource == "new") {
        std::sort(g_app.visibleCardIdx.begin(), g_app.visibleCardIdx.end(),
            [](uint16_t a, uint16_t b) {
                const CardMeta &ca = g_app.libraryCards[a];
                const CardMeta &cb = g_app.libraryCards[b];
                if (ca.addedAt != cb.addedAt) return ca.addedAt > cb.addedAt;
                return app_state_natural_less(app_state_sort_key(ca.title), app_state_sort_key(cb.title));
            });
    } else if (!g_app.currentSeries.empty()) {
        std::sort(g_app.visibleCardIdx.begin(), g_app.visibleCardIdx.end(),
            [](uint16_t a, uint16_t b) {
                return cardComesBeforeInSeries(g_app.libraryCards[a], g_app.libraryCards[b]);
            });
    } else if (g_app.currentSort == "title_desc") {
        std::sort(g_app.visibleCardIdx.begin(), g_app.visibleCardIdx.end(),
            [](uint16_t a, uint16_t b) {
                return app_state_natural_less(app_state_sort_key(g_app.libraryCards[b].title),
                                              app_state_sort_key(g_app.libraryCards[a].title));
            });
    } else if (g_app.currentSort == "author") {
        std::sort(g_app.visibleCardIdx.begin(), g_app.visibleCardIdx.end(),
            [](uint16_t a, uint16_t b) {
                const CardMeta &ca = g_app.libraryCards[a];
                const CardMeta &cb = g_app.libraryCards[b];
                std::string aa = trimLowerKey(ca.author);
                std::string ab = trimLowerKey(cb.author);
                if (aa != ab) {
                    if (aa.empty() != ab.empty()) return !aa.empty();
                    return app_state_natural_less(ca.author, cb.author);
                }
                std::string sa = trimLowerKey(ca.series);
                std::string sb = trimLowerKey(cb.series);
                if (!sa.empty() && sa == sb) return cardComesBeforeInSeries(ca, cb);
                return app_state_natural_less(app_state_sort_key(ca.title), app_state_sort_key(cb.title));
            });
    } else if (g_app.currentSort == "series") {
        std::sort(g_app.visibleCardIdx.begin(), g_app.visibleCardIdx.end(),
            [](uint16_t a, uint16_t b) {
                const CardMeta &ca = g_app.libraryCards[a];
                const CardMeta &cb = g_app.libraryCards[b];
                std::string sa = trimLowerKey(ca.series);
                std::string sb = trimLowerKey(cb.series);
                if (!sa.empty() && sa == sb) {
                    return cardComesBeforeInSeries(ca, cb);
                }
                std::string ka = app_state_sort_key(!ca.series.empty() ? ca.series : ca.title);
                std::string kb = app_state_sort_key(!cb.series.empty() ? cb.series : cb.title);
                if (trimLowerKey(ka) != trimLowerKey(kb)) {
                    return app_state_natural_less(ka, kb);
                }
                return cardComesBeforeInSeries(ca, cb);
            });
    } else {
        std::sort(g_app.visibleCardIdx.begin(), g_app.visibleCardIdx.end(),
            [](uint16_t a, uint16_t b) {
                return app_state_natural_less(app_state_sort_key(g_app.libraryCards[a].title),
                                              app_state_sort_key(g_app.libraryCards[b].title));
            });
    }

    int maxP = app_state_max_page();
    g_app.currentPage = std::max(0, std::min(targetPage, maxP - 1));
    size_t visSz = g_app.visibleCardIdx.size();
    size_t libSz = g_app.libraryCards.size();
    int curP = g_app.currentPage;
    app_state_unlock();
    ESP_LOGI(TAG, "view %u/%u cards (src=%s author=%s series=%s page=%d/%d)",
             (unsigned)visSz, (unsigned)libSz,
             g_app.currentSource.empty() ? "*" : g_app.currentSource.c_str(),
             g_app.currentAuthor.empty() ? "*" : g_app.currentAuthor.c_str(),
             g_app.currentSeries.empty() ? "*" : g_app.currentSeries.c_str(),
             curP + 1, maxP);
}

std::vector<AuthorInfo> app_state_build_authors() {
    struct Entry {
        std::string display;
        int count = 0;
    };
    std::map<std::string, Entry> counts;
    for (const auto &c : g_app.libraryCards) {
        std::string key = trimLowerKey(c.author);
        if (key.empty()) continue;
        auto &e = counts[key];
        if (e.display.empty()) e.display = c.author;
        e.count++;
    }
    std::vector<AuthorInfo> out;
    out.reserve(counts.size());
    for (const auto &kv : counts) {
        out.push_back({kv.second.display, kv.second.count});
    }
    std::sort(out.begin(), out.end(), [](const AuthorInfo &a, const AuthorInfo &b) {
        return app_state_natural_less(a.name, b.name);
    });
    return out;
}

std::vector<SeriesDetail> app_state_build_series(bool expand) {
    struct Group {
        std::string display;
        std::vector<int> indices;
    };
    std::map<std::string, Group> smap;
    for (int i = 0; i < (int)g_app.libraryCards.size(); i++) {
        std::string key = trimLowerKey(g_app.libraryCards[i].series);
        if (key.empty()) continue;
        auto &g = smap[key];
        if (g.display.empty()) g.display = g_app.libraryCards[i].series;
        g.indices.push_back(i);
    }
    std::vector<SeriesDetail> out;
    for (const auto &kv : smap) {
        if (kv.second.indices.size() < 2) continue;
        SeriesDetail s;
        s.name = kv.second.display;
        s.count = (int)kv.second.indices.size();
        if (expand) {
            s.cards.reserve(kv.second.indices.size());
            for (int idx : kv.second.indices) {
                s.cards.push_back({
                    g_app.libraryCards[idx].id,
                    g_app.libraryCards[idx].title,
                    g_app.libraryCards[idx].sequenceNumber,
                });
            }
            std::sort(s.cards.begin(), s.cards.end(),
                [](const SeriesDetail::Card &a, const SeriesDetail::Card &b) {
                    const bool aNum = a.sequenceNumber > 0;
                    const bool bNum = b.sequenceNumber > 0;
                    if (aNum && bNum && a.sequenceNumber != b.sequenceNumber) {
                        return a.sequenceNumber < b.sequenceNumber;
                    }
                    if (aNum != bNum) return aNum;
                    if (a.title != b.title) return app_state_natural_less(a.title, b.title);
                    return a.id < b.id;
                });
        }
        out.push_back(std::move(s));
    }
    std::sort(out.begin(), out.end(), [](const SeriesDetail &a, const SeriesDetail &b) {
        return app_state_natural_less(app_state_sort_key(a.name), app_state_sort_key(b.name));
    });
    return out;
}

// ---------- PSRAM LRU Cover Cache ----------

void cover_cache_lock() {
    if (!s_coverMtx) s_coverMtx = xSemaphoreCreateMutex();
    xSemaphoreTake(s_coverMtx, portMAX_DELAY);
}

void cover_cache_unlock() {
    if (s_coverMtx) xSemaphoreGive(s_coverMtx);
}

uint32_t cover_cache_extract_accent_rgb565(const uint8_t *rgb565, int w, int h) {
    if (!rgb565 || w <= 0 || h <= 0) return 0;

    struct Bucket {
        uint64_t sumR = 0;
        uint64_t sumG = 0;
        uint64_t sumB = 0;
        uint64_t weight = 0;
    };
    Bucket buckets[12];

    for (int y = 0; y < h; y += 4) {
        const uint8_t *row = rgb565 + (size_t)y * (size_t)w * 2;
        for (int x = 0; x < w; x += 4) {
            uint16_t px = (uint16_t)row[x * 2] | ((uint16_t)row[x * 2 + 1] << 8);
            int r5 = (px >> 11) & 0x1F;
            int g6 = (px >> 5) & 0x3F;
            int b5 = px & 0x1F;
            int r = (r5 << 3) | (r5 >> 2);
            int g = (g6 << 2) | (g6 >> 4);
            int b = (b5 << 3) | (b5 >> 2);

            int mx = std::max(r, std::max(g, b));
            int mn = std::min(r, std::min(g, b));
            int sat = mx - mn;
            if (mx < 32 || mn > 224 || sat < 28) continue;

            // Approximate hue bucket 0..11 (30 deg per bucket)
            int hDeg = 0;
            if (mx == r) {
                hDeg = (60 * (g - b)) / sat;
                if (hDeg < 0) hDeg += 360;
            } else if (mx == g) {
                hDeg = 120 + (60 * (b - r)) / sat;
            } else {
                hDeg = 240 + (60 * (r - g)) / sat;
            }
            if (hDeg < 0) hDeg += 360;
            int bIdx = (hDeg / 30) % 12;
            uint64_t wt = (uint64_t)sat;
            buckets[bIdx].sumR += (uint64_t)r * wt;
            buckets[bIdx].sumG += (uint64_t)g * wt;
            buckets[bIdx].sumB += (uint64_t)b * wt;
            buckets[bIdx].weight += wt;
        }
    }

    int best = -1;
    uint64_t bestW = 0;
    for (int i = 0; i < 12; i++) {
        if (buckets[i].weight > bestW) {
            bestW = buckets[i].weight;
            best = i;
        }
    }
    if (best < 0 || bestW == 0) return 0;

    uint32_t avgR = (uint32_t)(buckets[best].sumR / bestW);
    uint32_t avgG = (uint32_t)(buckets[best].sumG / bestW);
    uint32_t avgB = (uint32_t)(buckets[best].sumB / bestW);
    uint32_t rgb = ((avgR & 0xFFu) << 16) | ((avgG & 0xFFu) << 8) | (avgB & 0xFFu);
    return rgb != 0 ? rgb : 0x010101u;
}

uint32_t cover_cache_get_accent(const std::string &id) {
    if (id.empty()) return 0;
    cover_cache_lock();
    auto it = s_coverCache.find(id);
    uint32_t acc = (it != s_coverCache.end() && it->second && it->second->hasAccent)
                       ? it->second->accentRgb
                       : 0;
    cover_cache_unlock();
    return acc;
}

const lv_image_dsc_t *cover_cache_get_dsc(const std::string &id) {
    cover_cache_lock();
    auto it = s_coverCache.find(id);
    const lv_image_dsc_t *dsc = nullptr;
    if (it != s_coverCache.end() && it->second && it->second->data) {
        it->second->lastUsed = ++s_lruClock;
        dsc = &it->second->dsc;
    }
    cover_cache_unlock();
    return dsc;
}

bool cover_cache_has(const std::string &id) {
    cover_cache_lock();
    auto it = s_coverCache.find(id);
    bool has = (it != s_coverCache.end() && it->second && it->second->data != nullptr);
    cover_cache_unlock();
    return has;
}

void cover_cache_insert(const std::string &id, uint8_t *alignedRgb565) {
    if (id.empty() || !alignedRgb565) return;
    cover_cache_lock();
    auto it = s_coverCache.find(id);
    if (it != s_coverCache.end() && it->second && it->second->data) {
        // Keep existing descriptor pointer stable for UI thread.
        cover_cache_unlock();
        heap_caps_free(alignedRgb565);
        return;
    }
    CachedCover *cv = new CachedCover();
    cv->data = alignedRgb565;
    cv->lastUsed = ++s_lruClock;
    cv->accentRgb = cover_cache_extract_accent_rgb565(alignedRgb565, THUMB_SIZE, THUMB_SIZE);
    cv->hasAccent = (cv->accentRgb != 0);
    memset(&cv->dsc, 0, sizeof(cv->dsc));
    cv->dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    cv->dsc.header.cf = LV_COLOR_FORMAT_RGB565;
    cv->dsc.header.w = THUMB_SIZE;
    cv->dsc.header.h = THUMB_SIZE;
    cv->dsc.header.stride = THUMB_SIZE * 2;
    cv->dsc.data_size = THUMB_BYTES;
    cv->dsc.data = cv->data;
    s_coverCache[id] = cv;
    s_noCoverIds.erase(id);
    cover_cache_unlock();
}

bool cover_cache_is_no_cover(const std::string &id) {
    cover_cache_lock();
    bool has = s_noCoverIds.count(id) > 0;
    cover_cache_unlock();
    return has;
}

void cover_cache_mark_no_cover(const std::string &id) {
    if (id.empty()) return;
    cover_cache_lock();
    s_noCoverIds.insert(id);
    cover_cache_unlock();
}

void cover_cache_clear_no_cover() {
    cover_cache_lock();
    s_noCoverIds.clear();
    cover_cache_unlock();
}

void cover_cache_evict(int keepStart, int keepEnd,
                       const std::function<void(const lv_image_dsc_t *)> &onBeforeFree) {
    cover_cache_lock();
    if (s_coverCache.size() <= COVER_CACHE_MAX_RESIDENT) {
        cover_cache_unlock();
        return;
    }

    auto inKeepWindow = [&](const std::string &id) -> bool {
        if (!g_app.nowPlayingId.empty() && id == g_app.nowPlayingId) return true;
        for (int i = keepStart; i < keepEnd; i++) {
            const CardMeta *c = app_state_visible_card(i);
            if (c && c->id == id) return true;
        }
        return false;
    };

    std::vector<std::pair<uint32_t, std::string>> candidates;
    candidates.reserve(s_coverCache.size());
    for (const auto &kv : s_coverCache) {
        if (!inKeepWindow(kv.first)) {
            candidates.push_back({kv.second ? kv.second->lastUsed : 0, kv.first});
        }
    }
    std::sort(candidates.begin(), candidates.end(),
              [](const auto &a, const auto &b) { return a.first < b.first; });

    size_t toEvict = s_coverCache.size() - COVER_CACHE_MAX_RESIDENT;
    for (size_t i = 0; i < toEvict && i < candidates.size(); i++) {
        auto it = s_coverCache.find(candidates[i].second);
        if (it == s_coverCache.end()) continue;
        CachedCover *cv = it->second;
        s_coverCache.erase(it);
        if (cv) {
            if (onBeforeFree) onBeforeFree(&cv->dsc);
            heap_caps_free(cv->data);
            delete cv;
        }
    }
    cover_cache_unlock();
}

void cover_cache_remove(const std::string &id,
                        const std::function<void(const lv_image_dsc_t *)> &onBeforeFree) {
    if (id.empty()) return;
    cover_cache_lock();
    s_noCoverIds.erase(id);
    auto it = s_coverCache.find(id);
    if (it != s_coverCache.end()) {
        CachedCover *cv = it->second;
        s_coverCache.erase(it);
        if (cv) {
            if (onBeforeFree) onBeforeFree(&cv->dsc);
            heap_caps_free(cv->data);
            delete cv;
        }
    }
    cover_cache_unlock();
}

void cover_cache_clear(const std::function<void(const lv_image_dsc_t *)> &onBeforeFree) {
    cover_cache_lock();
    for (auto &kv : s_coverCache) {
        CachedCover *cv = kv.second;
        if (cv) {
            if (onBeforeFree) onBeforeFree(&cv->dsc);
            heap_caps_free(cv->data);
            delete cv;
        }
    }
    s_coverCache.clear();
    s_noCoverIds.clear();
    cover_cache_unlock();
}

size_t cover_cache_count() {
    cover_cache_lock();
    size_t n = s_coverCache.size();
    cover_cache_unlock();
    return n;
}
