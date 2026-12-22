// ui_grid.cpp — 1024x600 Material 3 tablet shell: left Navigation Rail,
// Editorial Home shelves, frameless 5x2 Library grid with A-Z drag callout,
// inline Series & Authors split views, page dots, and floating Mini-Player.
#include "ui_internal.h"
#include "ui_theme.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "esp_log.h"
#include "esp_timer.h"
#include "lvgl.h"

#include "app/app_state.h"
#include "app/config.h"
#include "board/board.h"
#include "net/net_task.h"

static const char *TAG = "ui_grid";

static const int kNavRailW = 96;
static const int kContentX = kNavRailW;                       // 96
static const int kContentW = BOARD_LCD_H_RES - kNavRailW;     // 928
static const int kBotDockH = 76;
static const int kContentH = BOARD_LCD_V_RES - kBotDockH;     // 524

static const int kLibHdrH  = 58;
static const int kAzRailW  = 44;
static const int kGridW    = 880;
static const int kGridH    = 460;

enum NavTab {
    kTabHome = 0,
    kTabLibrary = 1,
    kTabSeries = 2,
    kTabAuthors = 3,
};

static int s_activeTab = kTabHome;

// Navigation rail
static lv_obj_t *s_scr = nullptr;
static lv_obj_t *s_navRail = nullptr;
static lv_obj_t *s_navBtn[4] = {};
static lv_obj_t *s_navPill[4] = {};
static lv_obj_t *s_navIcon[4] = {};
static lv_obj_t *s_navLbl[4] = {};
static lv_obj_t *s_settingsBtn = nullptr;
static lv_obj_t *s_settingsIcon = nullptr;

// Top-right status & hidden 5-tap dev trigger
static lv_obj_t *s_statusLbl = nullptr;
static uint64_t  s_devTapTimes[5] = {};

// View containers
static lv_obj_t *s_homeView = nullptr;
static lv_obj_t *s_libraryView = nullptr;
static lv_obj_t *s_browseView = nullptr;

// Editorial Home widgets
static const int kHomeSlots = 4;
static lv_obj_t *s_homeTitle = nullptr;
static lv_obj_t *s_homeRecentHdr = nullptr;
static lv_obj_t *s_homeRecentWrap[kHomeSlots] = {};
static lv_obj_t *s_homeRecentFrame[kHomeSlots] = {};
static lv_obj_t *s_homeRecentImg[kHomeSlots] = {};
static lv_obj_t *s_homeRecentLbl[kHomeSlots] = {};
static std::string s_homeRecentIds[kHomeSlots];

static lv_obj_t *s_homeSeriesHdr = nullptr;
static lv_obj_t *s_homeSeeAllBtn = nullptr;
static lv_obj_t *s_homeSeeAllLbl = nullptr;
static lv_obj_t *s_homeSeriesWrap[kHomeSlots] = {};
static lv_obj_t *s_homeSeriesBackImg[kHomeSlots] = {};
static lv_obj_t *s_homeSeriesFrontImg[kHomeSlots] = {};
static lv_obj_t *s_homeSeriesTitle[kHomeSlots] = {};
static lv_obj_t *s_homeSeriesSub[kHomeSlots] = {};
static std::string s_homeSeriesNames[kHomeSlots];
static std::string s_homeSeriesFrontIds[kHomeSlots];
static std::string s_homeSeriesBackIds[kHomeSlots];
static bool        s_homeRow2IsCards = false;

// Library filter chips & 5x2 frameless grid
static lv_obj_t *s_allBtn = nullptr;
static lv_obj_t *s_allLbl = nullptr;
static lv_obj_t *s_recentBtn = nullptr;
static lv_obj_t *s_recentLbl = nullptr;
static lv_obj_t *s_newBtn = nullptr;
static lv_obj_t *s_newLbl = nullptr;
static lv_obj_t *s_creativeBtn = nullptr;
static lv_obj_t *s_creativeLbl = nullptr;
static lv_obj_t *s_purchasedBtn = nullptr;
static lv_obj_t *s_purchasedLbl = nullptr;
static lv_obj_t *s_podcastsBtn = nullptr;
static lv_obj_t *s_podcastsLbl = nullptr;
static lv_obj_t *s_filterChip = nullptr;
static lv_obj_t *s_filterChipLbl = nullptr;

static lv_obj_t *s_grid = nullptr;
static lv_obj_t *s_emptyBox = nullptr;
static lv_obj_t *s_emptyLbl = nullptr;
static lv_obj_t *s_showAllBtn = nullptr;
static lv_obj_t *s_slotFrame[PAGE_SIZE] = {};
static lv_obj_t *s_slotImg[PAGE_SIZE] = {};
static lv_obj_t *s_slotBadge[PAGE_SIZE] = {};
static lv_obj_t *s_slotLbl[PAGE_SIZE] = {};
static std::string s_slotId[PAGE_SIZE];

static lv_obj_t *s_rail = nullptr;
static lv_obj_t *s_railLetters[26] = {};
static lv_obj_t *s_railBubble = nullptr;
static lv_obj_t *s_railBubbleLbl = nullptr;
static char      s_lastRailLetter = 0;

// Inline Series & Authors split views
static lv_obj_t *s_browseLeftList = nullptr;
static lv_obj_t *s_browseRightTitle = nullptr;
static lv_obj_t *s_browseRightFilterBtn = nullptr;
static lv_obj_t *s_browseRightGrid = nullptr;
static int       s_browseSelectedIdx = 0;
static std::vector<SeriesDetail> s_browseSeries;
static std::vector<AuthorInfo>   s_browseAuthors;
static std::vector<std::string>  s_browseLeftCardIds;
static std::vector<std::string>  s_browseGridCardIds;
static std::vector<lv_obj_t *>   s_browseLeftImgs;
static std::vector<lv_obj_t *>   s_browseRightImgs;

// Bottom dock & Floating Mini-Player
static lv_obj_t *s_botDock = nullptr;
static lv_obj_t *s_libBotControls = nullptr;
static lv_obj_t *s_prevBtn = nullptr;
static lv_obj_t *s_prevLbl = nullptr;
static lv_obj_t *s_nextBtn = nullptr;
static lv_obj_t *s_nextLbl = nullptr;
static lv_obj_t *s_sortBtn = nullptr;
static lv_obj_t *s_sortLbl = nullptr;
static lv_obj_t *s_pageDotsRow = nullptr;

static lv_obj_t *s_npPill = nullptr;
static lv_obj_t *s_npImg = nullptr;
static lv_obj_t *s_npIdleBadge = nullptr;
static lv_obj_t *s_npIdleIcon = nullptr;
static lv_obj_t *s_npDot = nullptr;
static lv_obj_t *s_npTitleLbl = nullptr;
static lv_obj_t *s_npPlayerLbl = nullptr;
static lv_obj_t *s_npPlayPauseBtn = nullptr;
static lv_obj_t *s_npPlayPauseLbl = nullptr;

// Loading & pagination guard
static bool     s_loading = false;
static uint64_t s_loadingStartMs = 0;
static int      s_pendingPage = -1;
static int      s_lastNavDir = 1;

static void applyPlaceholderTile(lv_obj_t *img, const char *id) {
    if (!img) return;
    lv_color_t c = lv_color_hsv_to_rgb(theme::hue_for_id(id), 45, 55);
    lv_obj_set_style_bg_color(img, c, 0);
    lv_obj_set_style_bg_opa(img, LV_OPA_COVER, 0);
    lv_obj_invalidate(img);
}

static void gridAnimX(void *obj, int32_t v) {
    lv_obj_set_style_translate_x((lv_obj_t *)obj, v, 0);
}

static void animateGridIn(int dir) {
    if (!s_grid) return;
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, s_grid);
    lv_anim_set_exec_cb(&a, gridAnimX);
    lv_anim_set_values(&a, dir * 56, 0);
    lv_anim_set_duration(&a, 150);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_start(&a);
}

static void resetBtnColorCb(lv_timer_t *t) {
    lv_obj_t *b = (lv_obj_t *)lv_timer_get_user_data(t);
    if (b) lv_obj_set_style_bg_color(b, lv_color_hex(theme::current().bgElevated), 0);
    lv_timer_delete(t);
}

static void flashBtn(lv_obj_t *b) {
    if (!b) return;
    lv_obj_set_style_bg_color(b, lv_color_hex(theme::current().accentPrimary), 0);
    lv_timer_t *t = lv_timer_create(resetBtnColorCb, 160, b);
    lv_timer_set_repeat_count(t, 1);
}

void ui_grid_detach_cover_dsc(const lv_image_dsc_t *dsc) {
    if (!dsc) return;
    auto detachIfMatch = [&](lv_obj_t *img) {
        if (img && lv_image_get_src(img) == dsc) {
            lv_image_set_src(img, nullptr);
        }
    };
    for (int i = 0; i < PAGE_SIZE; i++) detachIfMatch(s_slotImg[i]);
    for (int i = 0; i < kHomeSlots; i++) {
        detachIfMatch(s_homeRecentImg[i]);
        detachIfMatch(s_homeSeriesBackImg[i]);
        detachIfMatch(s_homeSeriesFrontImg[i]);
    }
    for (lv_obj_t *img : s_browseLeftImgs) detachIfMatch(img);
    for (lv_obj_t *img : s_browseRightImgs) detachIfMatch(img);
    detachIfMatch(s_npImg);
    ui_modals_detach_cover_dsc(dsc);
    lv_image_cache_drop(dsc);
}

static char sortEntryLetter(const CardMeta &c) {
    if (g_app.currentSort == "author") {
        return !c.author.empty() ? app_state_jump_letter(c.author) : '#';
    }
    if (g_app.currentSort == "series" && !c.series.empty()) {
        return app_state_jump_letter(c.series);
    }
    return app_state_jump_letter(c.title);
}

static bool isRailEnabledForView() {
    return g_app.currentSource != "recent" &&
           g_app.currentSource != "new" &&
           g_app.currentSeries.empty();
}

static void updateTileActiveBorders() {
    const auto &p = theme::current();
    for (int i = 0; i < PAGE_SIZE; i++) {
        if (!s_slotFrame[i]) continue;
        bool playing = !g_app.nowPlayingId.empty() && s_slotId[i] == g_app.nowPlayingId;
        lv_obj_set_style_border_color(
            s_slotFrame[i], lv_color_hex(playing ? p.accentPlay : p.bgCanvas), 0);
        lv_obj_set_style_border_opa(s_slotFrame[i], playing ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    }
    for (int i = 0; i < kHomeSlots; i++) {
        if (!s_homeRecentFrame[i]) continue;
        bool playing = !g_app.nowPlayingId.empty() && s_homeRecentIds[i] == g_app.nowPlayingId;
        lv_obj_set_style_border_color(
            s_homeRecentFrame[i], lv_color_hex(playing ? p.accentPlay : p.bgCanvas), 0);
        lv_obj_set_style_border_opa(s_homeRecentFrame[i], playing ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    }
}

static void updateRailAppearance() {
    if (!s_rail) return;
    const auto &p = theme::current();
    bool enabled = isRailEnabledForView();
    lv_obj_set_hidden(s_rail, !enabled);
    if (!enabled) return;

    bool present[26] = {};
    for (size_t i = 0; i < g_app.visibleCardIdx.size(); i++) {
        const CardMeta *c = app_state_visible_card((int)i);
        if (!c) continue;
        char ch = sortEntryLetter(*c);
        if (ch >= 'A' && ch <= 'Z') present[ch - 'A'] = true;
    }
    for (int i = 0; i < 26; i++) {
        if (!s_railLetters[i]) continue;
        lv_obj_set_style_text_color(
            s_railLetters[i],
            lv_color_hex(present[i] ? p.textPrimary : p.textDim), 0);
    }
}

static void updatePaginationWidgets() {
    const auto &p = theme::current();
    int maxP = app_state_max_page();
    bool hasPrev = g_app.currentPage > 0;
    bool hasNext = g_app.currentPage + 1 < maxP;
    if (s_prevBtn) {
        lv_obj_set_style_opa(s_prevBtn, hasPrev ? LV_OPA_COVER : LV_OPA_40, 0);
        lv_obj_set_clickable(s_prevBtn, hasPrev);
    }
    if (s_nextBtn) {
        lv_obj_set_style_opa(s_nextBtn, hasNext ? LV_OPA_COVER : LV_OPA_40, 0);
        lv_obj_set_clickable(s_nextBtn, hasNext);
    }

    if (!s_pageDotsRow) return;
    lv_obj_clean(s_pageDotsRow);
    if (maxP <= 7) {
        for (int i = 0; i < maxP; i++) {
            bool active = (i == g_app.currentPage);
            lv_obj_t *dot = lv_obj_create(s_pageDotsRow);
            lv_obj_set_size(dot, active ? 22 : 8, 8);
            lv_obj_set_style_radius(dot, 4, 0);
            lv_obj_set_style_border_width(dot, 0, 0);
            lv_obj_set_style_pad_all(dot, 0, 0);
            lv_obj_set_style_bg_color(
                dot, lv_color_hex(active ? p.accentPrimary : p.borderMuted), 0);
            lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
            lv_obj_set_scrollable(dot, false);
            lv_obj_set_clickable(dot, false);
        }
    } else {
        lv_obj_t *lbl = lv_label_create(s_pageDotsRow);
        lv_label_set_text_fmt(lbl, "%d / %d", g_app.currentPage + 1, maxP);
        lv_obj_set_style_text_font(lbl, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(lbl, lv_color_hex(p.textMuted), 0);
    }
}

// ---------- Editorial Home Refresh ----------

static void bindCoverScaled(lv_obj_t *img, const std::string &cardId, int targetPx) {
    if (!img) return;
    const lv_image_dsc_t *dsc = cover_cache_get_dsc(cardId);
    if (dsc) {
        lv_obj_set_style_bg_color(img, lv_color_hex(theme::current().bgElevated), 0);
        lv_obj_set_style_bg_opa(img, LV_OPA_COVER, 0);
        lv_image_set_src(img, dsc);
        lv_image_set_scale(img, (targetPx * 256 + THUMB_SIZE - 1) / THUMB_SIZE);
        lv_obj_invalidate(img);
    } else {
        lv_image_set_src(img, nullptr);
        applyPlaceholderTile(img, cardId.c_str());
    }
}

static void rebindCoverIfMissing(lv_obj_t *img, const std::string &cardId, int targetPx) {
    if (!img || cardId.empty() || lv_image_get_src(img) != nullptr) return;
    const lv_image_dsc_t *dsc = cover_cache_get_dsc(cardId);
    if (!dsc) return;
    lv_image_cache_drop(dsc);
    bindCoverScaled(img, cardId, targetPx);
}

static void requestHomeCovers() {
    std::vector<std::string> wanted;
    wanted.reserve(kHomeSlots * 3 + 1);
    for (int i = 0; i < kHomeSlots; i++) {
        if (!s_homeRecentIds[i].empty())      wanted.push_back(s_homeRecentIds[i]);
        if (!s_homeSeriesFrontIds[i].empty()) wanted.push_back(s_homeSeriesFrontIds[i]);
        if (!s_homeSeriesBackIds[i].empty())  wanted.push_back(s_homeSeriesBackIds[i]);
    }
    if (!g_app.nowPlayingId.empty()) {
        wanted.push_back(g_app.nowPlayingId);
    }
    net_fetch_covers(wanted);
}

static void requestBrowseCovers() {
    std::vector<std::string> wanted;
    wanted.reserve(s_browseGridCardIds.size() + s_browseLeftCardIds.size() + 1);
    for (const std::string &id : s_browseGridCardIds) {
        if (!id.empty()) wanted.push_back(id);
    }
    int n = (int)s_browseLeftCardIds.size();
    if (n > 0) {
        int center = std::max(0, std::min(s_browseSelectedIdx, n - 1));
        if (!s_browseLeftCardIds[center].empty()) {
            wanted.push_back(s_browseLeftCardIds[center]);
        }
        for (int d = 1; center - d >= 0 || center + d < n; d++) {
            if (center - d >= 0 && !s_browseLeftCardIds[center - d].empty()) {
                wanted.push_back(s_browseLeftCardIds[center - d]);
            }
            if (center + d < n && !s_browseLeftCardIds[center + d].empty()) {
                wanted.push_back(s_browseLeftCardIds[center + d]);
            }
        }
    }
    if (!g_app.nowPlayingId.empty()) {
        wanted.push_back(g_app.nowPlayingId);
    }
    net_fetch_covers(wanted);
}

static void refreshHomeView() {
    if (!s_homeView) return;

    std::vector<const CardMeta *> picks;
    for (const std::string &id : g_app.recentCardIds) {
        const CardMeta *c = app_state_find_card(id);
        if (c) picks.push_back(c);
        if ((int)picks.size() >= kHomeSlots) break;
    }
    bool hadRecent = !picks.empty();
    for (const CardMeta &c : g_app.libraryCards) {
        if ((int)picks.size() >= kHomeSlots) break;
        bool already = false;
        for (const CardMeta *p : picks) {
            if (p->id == c.id) { already = true; break; }
        }
        if (!already && !c.lastPlayedAt.empty()) {
            picks.push_back(&c);
            hadRecent = true;
        }
    }
    for (const CardMeta &c : g_app.libraryCards) {
        if ((int)picks.size() >= kHomeSlots) break;
        bool already = false;
        for (const CardMeta *p : picks) {
            if (p->id == c.id) { already = true; break; }
        }
        if (!already) picks.push_back(&c);
    }

    if (s_homeRecentHdr) {
        lv_label_set_text(s_homeRecentHdr, hadRecent ? "Jump Back In" : "Quick Picks");
    }

    for (int i = 0; i < kHomeSlots; i++) {
        if (!s_homeRecentWrap[i]) continue;
        if (i < (int)picks.size()) {
            const CardMeta *c = picks[i];
            s_homeRecentIds[i] = c->id;
            lv_label_set_text(s_homeRecentLbl[i], c->title.c_str());
            bindCoverScaled(s_homeRecentImg[i], c->id, THUMB_SIZE);
            lv_obj_set_hidden(s_homeRecentWrap[i], false);
        } else {
            s_homeRecentIds[i].clear();
            if (s_homeRecentImg[i]) lv_image_set_src(s_homeRecentImg[i], nullptr);
            lv_obj_set_hidden(s_homeRecentWrap[i], true);
        }
    }

    auto seriesList = app_state_build_series(true);
    s_homeRow2IsCards = seriesList.empty();

    if (!seriesList.empty()) {
        if (s_homeSeriesHdr) lv_label_set_text(s_homeSeriesHdr, "Favourite Series");
        if (s_homeSeeAllBtn) lv_obj_set_hidden(s_homeSeeAllBtn, false);
        for (int i = 0; i < kHomeSlots; i++) {
            if (!s_homeSeriesWrap[i]) continue;
            if (i < (int)seriesList.size()) {
                const SeriesDetail &sd = seriesList[i];
                s_homeSeriesNames[i] = sd.name;
                lv_label_set_text(s_homeSeriesTitle[i], sd.name.c_str());
                lv_label_set_text_fmt(s_homeSeriesSub[i], "%d %s",
                                      sd.count, sd.count == 1 ? "book" : "books");
                if (!sd.cards.empty()) {
                    s_homeSeriesFrontIds[i] = sd.cards[0].id;
                    bindCoverScaled(s_homeSeriesFrontImg[i], sd.cards[0].id, 104);
                } else {
                    s_homeSeriesFrontIds[i].clear();
                }
                if (sd.cards.size() > 1) {
                    s_homeSeriesBackIds[i] = sd.cards[1].id;
                    bindCoverScaled(s_homeSeriesBackImg[i], sd.cards[1].id, 92);
                    lv_obj_set_hidden(s_homeSeriesBackImg[i], false);
                } else {
                    s_homeSeriesBackIds[i].clear();
                    if (s_homeSeriesBackImg[i]) lv_image_set_src(s_homeSeriesBackImg[i], nullptr);
                    lv_obj_set_hidden(s_homeSeriesBackImg[i], true);
                }
                lv_obj_set_hidden(s_homeSeriesWrap[i], false);
            } else {
                s_homeSeriesNames[i].clear();
                s_homeSeriesFrontIds[i].clear();
                s_homeSeriesBackIds[i].clear();
                if (s_homeSeriesFrontImg[i]) lv_image_set_src(s_homeSeriesFrontImg[i], nullptr);
                if (s_homeSeriesBackImg[i])  lv_image_set_src(s_homeSeriesBackImg[i], nullptr);
                lv_obj_set_hidden(s_homeSeriesWrap[i], true);
            }
        }
    } else {
        if (s_homeSeriesHdr) lv_label_set_text(s_homeSeriesHdr, "More in Library");
        if (s_homeSeeAllBtn) lv_obj_set_hidden(s_homeSeeAllBtn, g_app.libraryCards.empty());
        int offset = std::min((int)g_app.libraryCards.size(), kHomeSlots);
        for (int i = 0; i < kHomeSlots; i++) {
            if (!s_homeSeriesWrap[i]) continue;
            int idx = offset + i;
            if (idx < (int)g_app.libraryCards.size()) {
                const CardMeta &c = g_app.libraryCards[idx];
                s_homeSeriesNames[i] = c.id;
                s_homeSeriesFrontIds[i] = c.id;
                s_homeSeriesBackIds[i].clear();
                lv_label_set_text(s_homeSeriesTitle[i], c.title.c_str());
                lv_label_set_text(s_homeSeriesSub[i], c.author.empty() ? "Yoto Card" : c.author.c_str());
                bindCoverScaled(s_homeSeriesFrontImg[i], c.id, 104);
                if (s_homeSeriesBackImg[i]) lv_image_set_src(s_homeSeriesBackImg[i], nullptr);
                lv_obj_set_hidden(s_homeSeriesBackImg[i], true);
                lv_obj_set_hidden(s_homeSeriesWrap[i], false);
            } else {
                s_homeSeriesNames[i].clear();
                s_homeSeriesFrontIds[i].clear();
                s_homeSeriesBackIds[i].clear();
                if (s_homeSeriesFrontImg[i]) lv_image_set_src(s_homeSeriesFrontImg[i], nullptr);
                if (s_homeSeriesBackImg[i])  lv_image_set_src(s_homeSeriesBackImg[i], nullptr);
                lv_obj_set_hidden(s_homeSeriesWrap[i], true);
            }
        }
    }

    updateTileActiveBorders();
    if (s_activeTab == kTabHome) {
        requestHomeCovers();
    }
}

// ---------- Inline Series & Authors Split View ----------

static void populateBrowseRightPane() {
    if (!s_browseRightGrid) return;
    s_browseRightImgs.clear();
    s_browseGridCardIds.clear();
    lv_obj_clean(s_browseRightGrid);

    bool authorsMode = (s_activeTab == kTabAuthors);
    std::vector<const CardMeta *> cards;
    std::string heading;
    if (!authorsMode) {
        if (s_browseSelectedIdx >= 0 && s_browseSelectedIdx < (int)s_browseSeries.size()) {
            const auto &s = s_browseSeries[s_browseSelectedIdx];
            heading = s.name + "  (" + std::to_string(s.count) + ")";
            cards = app_state_cards_in_series(s.name);
        }
    } else {
        if (s_browseSelectedIdx >= 0 && s_browseSelectedIdx < (int)s_browseAuthors.size()) {
            const auto &a = s_browseAuthors[s_browseSelectedIdx];
            heading = a.name + "  (" + std::to_string(a.count) + ")";
            cards = app_state_cards_by_author(a.name);
        }
    }

    if (s_browseRightTitle) {
        lv_label_set_text(s_browseRightTitle, heading.empty() ? "Select a collection" : heading.c_str());
    }
    if (s_browseRightFilterBtn) {
        lv_obj_set_hidden(s_browseRightFilterBtn, cards.empty());
    }
    if (cards.empty()) {
        if (s_activeTab == kTabSeries || s_activeTab == kTabAuthors) {
            requestBrowseCovers();
        }
        return;
    }

    s_browseGridCardIds.reserve(cards.size());
    s_browseRightImgs.reserve(cards.size());
    for (size_t i = 0; i < cards.size(); i++) {
        const CardMeta *cm = cards[i];
        s_browseGridCardIds.push_back(cm->id);

        lv_obj_t *tile = lv_obj_create(s_browseRightGrid);
        lv_obj_set_size(tile, 188, 202);
        lv_obj_set_style_bg_opa(tile, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(tile, 0, 0);
        lv_obj_set_style_pad_all(tile, 2, 0);
        lv_obj_set_scrollable(tile, false);
        lv_obj_set_clickable(tile, true);
        lv_obj_set_gesture_bubble(tile, true);
        lv_obj_set_user_data(tile, (void *)(intptr_t)i);

        lv_obj_t *img = lv_image_create(tile);
        lv_obj_set_size(img, 144, 144);
        lv_obj_set_style_radius(img, 12, 0);
        lv_obj_set_style_clip_corner(img, true, 0);
        lv_obj_align(img, LV_ALIGN_TOP_MID, 0, 4);
        bindCoverScaled(img, cm->id, 144);
        s_browseRightImgs.push_back(img);

        if (cm->sequenceNumber > 0) {
            lv_obj_t *badge = lv_label_create(tile);
            lv_label_set_text_fmt(badge, "#%d", cm->sequenceNumber);
            lv_obj_set_style_bg_color(badge, lv_color_hex(theme::kAccentGreen), 0);
            lv_obj_set_style_bg_opa(badge, LV_OPA_COVER, 0);
            lv_obj_set_style_text_color(badge, lv_color_white(), 0);
            lv_obj_set_style_text_font(badge, &lv_font_montserrat_12, 0);
            lv_obj_set_style_pad_hor(badge, 6, 0);
            lv_obj_set_style_pad_ver(badge, 2, 0);
            lv_obj_set_style_radius(badge, 8, 0);
            lv_obj_align_to(badge, img, LV_ALIGN_TOP_RIGHT, -4, 4);
        }

        lv_obj_t *lbl = lv_label_create(tile);
        lv_label_set_text(lbl, cm->title.c_str());
        lv_label_set_long_mode(lbl, LV_LABEL_LONG_DOT);
        lv_obj_set_size(lbl, 180, 38);
        lv_obj_set_style_text_align(lbl, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_font(lbl, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(lbl, lv_color_hex(theme::current().textPrimary), 0);
        lv_obj_align(lbl, LV_ALIGN_BOTTOM_MID, 0, -2);

        lv_obj_add_event_cb(tile, [](lv_event_t *e) {
            size_t idx = (size_t)(intptr_t)lv_obj_get_user_data((lv_obj_t *)lv_event_get_target(e));
            if (idx < s_browseGridCardIds.size()) {
                std::string cid = s_browseGridCardIds[idx];
                std::string t = app_state_title_for_id(cid);
                ui_detail_open(cid, t);
            }
        }, LV_EVENT_CLICKED, nullptr);

        lv_obj_add_event_cb(tile, [](lv_event_t *e) {
            size_t idx = (size_t)(intptr_t)lv_obj_get_user_data((lv_obj_t *)lv_event_get_target(e));
            if (idx < s_browseGridCardIds.size()) {
                ui_play_card_now(s_browseGridCardIds[idx]);
            }
        }, LV_EVENT_LONG_PRESSED, nullptr);
    }

    if (s_activeTab == kTabSeries || s_activeTab == kTabAuthors) {
        requestBrowseCovers();
    }
}

static void refreshBrowseLeftHighlight() {
    if (!s_browseLeftList) return;
    const auto &p = theme::current();
    bool authorsMode = (s_activeTab == kTabAuthors);
    uint32_t cnt = lv_obj_get_child_count(s_browseLeftList);
    for (uint32_t i = 0; i < cnt; i++) {
        lv_obj_t *row = lv_obj_get_child(s_browseLeftList, (int32_t)i);
        if (!row) continue;
        bool sel = ((int)i == s_browseSelectedIdx);
        lv_obj_set_style_bg_color(
            row, lv_color_hex(sel ? (authorsMode ? p.accentPrimary : p.accentSecondary)
                                  : p.bgCard),
            0);
        lv_obj_t *nl = lv_obj_get_child(row, 1);
        if (nl) {
            lv_obj_set_style_text_color(
                nl, sel ? lv_color_white() : lv_color_hex(p.textPrimary), 0);
        }
    }
}

static void refreshBrowseView() {
    if (!s_browseLeftList) return;
    const auto &p = theme::current();
    s_browseLeftImgs.clear();
    s_browseLeftCardIds.clear();
    lv_obj_clean(s_browseLeftList);

    bool authorsMode = (s_activeTab == kTabAuthors);

    auto addLeftRow = [&](size_t idx, const std::string &title, int count, const std::string &thumbId) {
        lv_obj_t *b = lv_button_create(s_browseLeftList);
        lv_obj_set_size(b, LV_PCT(100), 60);
        lv_obj_set_style_bg_color(b, lv_color_hex(p.bgCard), 0);
        lv_obj_set_style_radius(b, 12, 0);
        lv_obj_set_style_shadow_width(b, 0, 0);
        lv_obj_set_style_pad_all(b, 8, 0);
        lv_obj_set_user_data(b, (void *)(intptr_t)idx);

        lv_obj_t *thumb = lv_image_create(b);
        lv_obj_set_size(thumb, 44, 44);
        lv_obj_set_style_radius(thumb, 8, 0);
        lv_obj_set_style_clip_corner(thumb, true, 0);
        lv_obj_align(thumb, LV_ALIGN_LEFT_MID, 0, 0);
        lv_obj_set_clickable(thumb, false);
        bindCoverScaled(thumb, thumbId, 44);
        s_browseLeftCardIds.push_back(thumbId);
        s_browseLeftImgs.push_back(thumb);

        // Name gets the full text column: wraps to at most 2 lines, then "...".
        // max_height clamps the auto-sized label so LONG_DOT actually truncates,
        // and LEFT_MID keeps 1-line names vertically centred.
        lv_obj_t *nl = lv_label_create(b);
        lv_label_set_text(nl, title.c_str());
        lv_label_set_long_mode(nl, LV_LABEL_LONG_DOT);
        lv_obj_set_width(nl, 198);
        lv_obj_set_style_max_height(nl, 2 * lv_font_get_line_height(&lv_font_montserrat_14), 0);
        lv_obj_set_style_text_font(nl, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(nl, lv_color_hex(p.textPrimary), 0);
        lv_obj_align(nl, LV_ALIGN_LEFT_MID, 54, 0);
        lv_obj_set_clickable(nl, false);

        // Book count as a compact pill on the thumbnail corner (frees the text column).
        lv_obj_t *badge = lv_label_create(b);
        lv_label_set_text_fmt(badge, "%d", count);
        lv_obj_set_style_bg_color(badge, lv_color_hex(theme::kAccentGreen), 0);
        lv_obj_set_style_bg_opa(badge, LV_OPA_COVER, 0);
        lv_obj_set_style_text_color(badge, lv_color_white(), 0);
        lv_obj_set_style_text_font(badge, &lv_font_montserrat_12, 0);
        lv_obj_set_style_pad_hor(badge, 5, 0);
        lv_obj_set_style_pad_ver(badge, 1, 0);
        lv_obj_set_style_radius(badge, 7, 0);
        lv_obj_set_style_min_width(badge, 18, 0);
        lv_obj_set_style_text_align(badge, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_align_to(badge, thumb, LV_ALIGN_BOTTOM_RIGHT, 6, 4);
        lv_obj_set_clickable(badge, false);

        lv_obj_add_event_cb(b, [](lv_event_t *e) {
            s_browseSelectedIdx = (int)(intptr_t)lv_obj_get_user_data((lv_obj_t *)lv_event_get_target(e));
            refreshBrowseLeftHighlight();
            populateBrowseRightPane();
        }, LV_EVENT_CLICKED, nullptr);
    };

    if (!authorsMode) {
        s_browseSeries = app_state_build_series(true);
        if (s_browseSeries.empty()) {
            lv_obj_t *l = lv_label_create(s_browseLeftList);
            lv_label_set_text(l, "No series detected");
            lv_obj_set_style_text_font(l, &lv_font_montserrat_16, 0);
            lv_obj_set_style_text_color(l, lv_color_hex(theme::kTextMuted), 0);
            lv_obj_set_style_pad_all(l, 12, 0);
            populateBrowseRightPane();
            return;
        }
        if (s_browseSelectedIdx < 0 || s_browseSelectedIdx >= (int)s_browseSeries.size()) {
            s_browseSelectedIdx = 0;
        }
        for (size_t i = 0; i < s_browseSeries.size(); i++) {
            std::string tid = !s_browseSeries[i].cards.empty() ? s_browseSeries[i].cards[0].id : "";
            addLeftRow(i, s_browseSeries[i].name, s_browseSeries[i].count, tid);
        }
    } else {
        s_browseAuthors = app_state_build_authors();
        if (s_browseAuthors.empty()) {
            lv_obj_t *l = lv_label_create(s_browseLeftList);
            lv_label_set_text(l, "No authors found");
            lv_obj_set_style_text_font(l, &lv_font_montserrat_16, 0);
            lv_obj_set_style_text_color(l, lv_color_hex(theme::kTextMuted), 0);
            lv_obj_set_style_pad_all(l, 12, 0);
            populateBrowseRightPane();
            return;
        }
        if (s_browseSelectedIdx < 0 || s_browseSelectedIdx >= (int)s_browseAuthors.size()) {
            s_browseSelectedIdx = 0;
        }
        for (size_t i = 0; i < s_browseAuthors.size(); i++) {
            auto acards = app_state_cards_by_author(s_browseAuthors[i].name);
            std::string tid = !acards.empty() ? acards[0]->id : "";
            addLeftRow(i, s_browseAuthors[i].name, s_browseAuthors[i].count, tid);
        }
    }

    refreshBrowseLeftHighlight();
    populateBrowseRightPane();
}

// ---------- Tab Switching & Public Render API ----------

static void updateNavRailAppearance() {
    const auto &p = theme::current();
    for (int i = 0; i < 4; i++) {
        bool act = (i == s_activeTab);
        if (s_navPill[i]) {
            lv_obj_set_style_bg_color(s_navPill[i], lv_color_hex(p.accentPrimary), 0);
            lv_obj_set_style_bg_opa(s_navPill[i], act ? LV_OPA_30 : LV_OPA_TRANSP, 0);
            lv_obj_set_style_border_width(s_navPill[i], act ? 1 : 0, 0);
            lv_obj_set_style_border_color(s_navPill[i], lv_color_hex(p.accentPrimary), 0);
        }
        if (s_navIcon[i]) {
            lv_obj_set_style_text_color(
                s_navIcon[i], lv_color_hex(act ? p.accentPrimary : p.textMuted), 0);
        }
        if (s_navLbl[i]) {
            lv_obj_set_style_text_color(
                s_navLbl[i], lv_color_hex(act ? p.textPrimary : p.textMuted), 0);
        }
    }
}

void ui_grid_show_tab(int tab) {
    if (tab < kTabHome || tab > kTabAuthors) tab = kTabHome;
    s_activeTab = tab;
    updateNavRailAppearance();

    if (s_homeView)       lv_obj_set_hidden(s_homeView, s_activeTab != kTabHome);
    if (s_libraryView)    lv_obj_set_hidden(s_libraryView, s_activeTab != kTabLibrary);
    if (s_browseView)     lv_obj_set_hidden(s_browseView, s_activeTab != kTabSeries && s_activeTab != kTabAuthors);
    if (s_libBotControls) lv_obj_set_hidden(s_libBotControls, s_activeTab != kTabLibrary);
    if (s_railBubble)     lv_obj_set_hidden(s_railBubble, true);

    if (s_activeTab == kTabHome) {
        refreshHomeView();
    } else if (s_activeTab == kTabSeries || s_activeTab == kTabAuthors) {
        s_browseSelectedIdx = 0;
        refreshBrowseView();
    } else if (s_activeTab == kTabLibrary) {
        net_fetch_covers({});
        ui_grid_render();
    }
}

void ui_grid_render() {
    if (!s_grid) return;

    int keepStart = std::max(0, (g_app.currentPage - 1) * PAGE_SIZE);
    int keepEnd   = std::min((int)g_app.visibleCardIdx.size(), (g_app.currentPage + 2) * PAGE_SIZE);
    cover_cache_evict(keepStart, keepEnd, ui_grid_detach_cover_dsc);

    int start = g_app.currentPage * PAGE_SIZE;
    int end   = std::min((int)g_app.visibleCardIdx.size(), start + PAGE_SIZE);
    bool showSeqBadge = !g_app.currentSeries.empty() || g_app.currentSort == "series";

    for (int i = 0; i < PAGE_SIZE; i++) {
        lv_obj_t *cont = lv_obj_get_child(s_grid, i);
        if (!cont) continue;

        if (i < end - start) {
            const CardMeta *cm = app_state_visible_card(start + i);
            if (!cm) continue;
            s_slotId[i] = cm->id;

            lv_label_set_text(s_slotLbl[i], cm->title.c_str());
            if (s_slotBadge[i]) {
                if (cm->sequenceNumber > 0 && showSeqBadge) {
                    lv_label_set_text_fmt(s_slotBadge[i], "#%d", cm->sequenceNumber);
                    lv_obj_set_hidden(s_slotBadge[i], false);
                } else {
                    lv_obj_set_hidden(s_slotBadge[i], true);
                }
            }

            const lv_image_dsc_t *dsc = cover_cache_get_dsc(cm->id);
            if (dsc) {
                lv_image_set_src(s_slotImg[i], dsc);
                lv_obj_invalidate(s_slotImg[i]);
            } else {
                lv_image_set_src(s_slotImg[i], nullptr);
                applyPlaceholderTile(s_slotImg[i], cm->id.c_str());
            }
            lv_obj_set_hidden(cont, false);
        } else {
            lv_obj_set_hidden(cont, true);
            if (s_slotImg[i]) lv_image_set_src(s_slotImg[i], nullptr);
            s_slotId[i].clear();
        }
    }

    updateTileActiveBorders();
    updatePaginationWidgets();
    updateRailAppearance();

    if (s_emptyBox) {
        bool empty = g_app.visibleCardIdx.empty() && !g_app.libraryCards.empty();
        lv_obj_set_hidden(s_emptyBox, !empty);
        if (empty && s_emptyLbl) {
            if (!g_app.currentSeries.empty()) {
                lv_label_set_text_fmt(s_emptyLbl, "No cards found in \"%s\"", g_app.currentSeries.c_str());
            } else if (!g_app.currentAuthor.empty()) {
                lv_label_set_text_fmt(s_emptyLbl, "No cards found by %s", g_app.currentAuthor.c_str());
            } else if (g_app.currentSource == "podcasts") {
                lv_label_set_text(s_emptyLbl, "No podcast cards in this library");
            } else if (g_app.currentSource == "creative") {
                lv_label_set_text(s_emptyLbl, "No Make-Your-Own cards found");
            } else {
                lv_label_set_text(s_emptyLbl, "No matching cards");
            }
        }
    }
}

void ui_grid_load_page(int page, int navDir) {
    s_loading = true;
    s_loadingStartMs = (uint64_t)(esp_timer_get_time() / 1000ULL);
    s_lastNavDir = navDir;
    g_app.currentPage = std::max(0, std::min(page, app_state_max_page() - 1));
    s_pendingPage = -1;
    app_state_save_ui();

    ui_grid_render();
    if (s_activeTab == kTabLibrary) animateGridIn(navDir);

    if (g_app.visibleCardIdx.empty()) {
        if (g_app.currentSource == "recent")        ui_grid_set_status("No recent plays");
        else if (g_app.currentSource == "new")      ui_grid_set_status("No dated cards");
        else if (g_app.currentSource == "podcasts") ui_grid_set_status("No podcasts");
        else                                        ui_grid_set_status("No cards");
        s_loading = false;
        return;
    }

    int start = g_app.currentPage * PAGE_SIZE;
    int count = std::min((int)g_app.visibleCardIdx.size() - start, PAGE_SIZE);
    bool allReady = true;
    for (int i = 0; i < count; i++) {
        const CardMeta *c = app_state_visible_card(start + i);
        if (c && !cover_cache_has(c->id) && !cover_cache_is_no_cover(c->id)) {
            allReady = false;
            break;
        }
    }

    if (allReady) {
        ui_grid_set_status("Ready");
        s_loading = false;
    } else {
        ui_grid_set_status("Loading covers...");
        net_fetch_page(g_app.currentPage);
    }
}

void ui_grid_go_to_page(int target, int navDir) {
    int maxP = app_state_max_page();
    target = std::max(0, std::min(target, maxP - 1));
    if (ui_grid_is_loading()) {
        s_pendingPage = target;
        s_lastNavDir = navDir;
        g_app.currentPage = target;
        ui_grid_render();
        if (s_activeTab == kTabLibrary) animateGridIn(navDir);
        ui_grid_set_status("Loading...");
    } else {
        ui_grid_load_page(target, navDir);
    }
}

void ui_grid_apply_view(int targetPage) {
    app_state_apply_view(targetPage);
    ui_grid_update_filter_buttons();
    s_pendingPage = -1;
    ui_grid_load_page(g_app.currentPage, 1);
    if (s_activeTab == kTabHome) {
        refreshHomeView();
    } else if (s_activeTab == kTabSeries || s_activeTab == kTabAuthors) {
        refreshBrowseView();
    }
    ui_grid_update_now_playing();
}

void ui_grid_update_filter_buttons() {
    const auto &p = theme::current();
    auto styleBtn = [&](lv_obj_t *b, lv_obj_t *lbl, bool active, uint32_t activeCol) {
        if (b) lv_obj_set_style_bg_color(b, lv_color_hex(active ? activeCol : p.bgElevated), 0);
        if (lbl) lv_obj_set_style_text_color(
            lbl, active ? lv_color_white() : lv_color_hex(p.textPrimary), 0);
    };

    bool isAll = g_app.currentSource.empty() && g_app.currentAuthor.empty() && g_app.currentSeries.empty();
    styleBtn(s_allBtn,       s_allLbl,       isAll,                               p.accentPrimary);
    styleBtn(s_recentBtn,    s_recentLbl,    g_app.currentSource == "recent",     p.accentSecondary);
    styleBtn(s_newBtn,       s_newLbl,       g_app.currentSource == "new",        theme::kAccentAmber);
    styleBtn(s_creativeBtn,  s_creativeLbl,  g_app.currentSource == "creative",   p.accentPlay);
    styleBtn(s_purchasedBtn, s_purchasedLbl, g_app.currentSource == "purchased",  p.accentPrimary);
    styleBtn(s_podcastsBtn,  s_podcastsLbl,  g_app.currentSource == "podcasts",   theme::kAccentAmber);

    bool browsingFilter = !g_app.currentSeries.empty() || !g_app.currentAuthor.empty();
    if (s_filterChip && s_filterChipLbl) {
        lv_obj_set_style_bg_color(s_filterChip, lv_color_hex(p.accentSecondary), 0);
        if (browsingFilter) {
            std::string txt = !g_app.currentSeries.empty() ? g_app.currentSeries : g_app.currentAuthor;
            txt += "  " LV_SYMBOL_CLOSE;
            lv_label_set_text(s_filterChipLbl, txt.c_str());
            lv_obj_set_hidden(s_filterChip, false);
        } else {
            lv_obj_set_hidden(s_filterChip, true);
        }
    }

    if (s_sortBtn && s_sortLbl) {
        bool sortFixed = (g_app.currentSource == "recent" || g_app.currentSource == "new" ||
                          !g_app.currentSeries.empty());
        const char *label = "Sort: A-Z";
        if (g_app.currentSource == "recent")        label = "Recent";
        else if (g_app.currentSource == "new")      label = "Newest";
        else if (!g_app.currentSeries.empty())      label = "Order: #";
        else if (g_app.currentSort == "title_desc") label = "Sort: Z-A";
        else if (g_app.currentSort == "author")     label = "Sort: Author";
        else if (g_app.currentSort == "series")     label = "Sort: Series";
        lv_label_set_text(s_sortLbl, label);
        lv_obj_set_clickable(s_sortBtn, !sortFixed);
        lv_obj_set_style_opa(s_sortBtn, sortFixed ? LV_OPA_50 : LV_OPA_COVER, 0);
    }
}

void ui_grid_update_now_playing() {
    const auto &p = theme::current();
    updateTileActiveBorders();

    bool hasCard = !g_app.nowPlayingId.empty();
    std::string dev = yotoGetDeviceName();
    if (dev.empty()) dev = "Yoto Player";

    if (s_npTitleLbl) {
        if (hasCard) {
            if (!g_app.nowPlayingTitle.empty()) {
                lv_label_set_text(s_npTitleLbl, g_app.nowPlayingTitle.c_str());
            } else {
                std::string t = app_state_title_for_id(g_app.nowPlayingId);
                lv_label_set_text(s_npTitleLbl, t.empty() ? "Playing" : t.c_str());
            }
        } else {
            lv_label_set_text(s_npTitleLbl, dev.c_str());
        }
    }

    if (s_npPlayerLbl) {
        std::string sub;
        if (!board_wifi_connected()) {
            sub = hasCard ? (dev + " - Offline") : "Offline";
        } else if (!g_app.deviceOnline) {
            sub = hasCard ? (dev + " - Standby") : "Standby";
        } else if (g_app.batteryLevel >= 0) {
            char bbuf[32];
            if (hasCard) snprintf(bbuf, sizeof(bbuf), "  (%d%%)", g_app.batteryLevel);
            else         snprintf(bbuf, sizeof(bbuf), "Ready  (%d%%)", g_app.batteryLevel);
            sub = hasCard ? (dev + bbuf) : std::string(bbuf);
        } else {
            sub = hasCard ? dev : "Ready";
        }
        lv_label_set_text(s_npPlayerLbl, sub.c_str());
    }

    if (s_npDot) {
        uint32_t col = p.textDim;
        if (board_wifi_connected()) {
            col = g_app.deviceOnline ? p.accentPlay : theme::kAccentAmber;
        }
        lv_obj_set_style_bg_color(s_npDot, lv_color_hex(col), 0);
    }

    if (s_npPlayPauseBtn && s_npPlayPauseLbl) {
        if (hasCard) {
            lv_obj_set_hidden(s_npPlayPauseBtn, false);
            lv_label_set_text(s_npPlayPauseLbl, g_app.isPlaying ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY);
            lv_obj_set_style_bg_color(
                s_npPlayPauseBtn,
                lv_color_hex(g_app.isPlaying ? p.bgElevated : p.accentPlay), 0);
            lv_obj_set_style_text_color(
                s_npPlayPauseLbl,
                g_app.isPlaying ? lv_color_hex(p.textPrimary) : lv_color_white(), 0);
        } else {
            lv_obj_set_hidden(s_npPlayPauseBtn, true);
        }
    }

    const lv_image_dsc_t *dsc = hasCard ? cover_cache_get_dsc(g_app.nowPlayingId) : nullptr;
    if (s_npImg) {
        lv_image_set_src(s_npImg, dsc);
        lv_obj_set_hidden(s_npImg, dsc == nullptr);
    }
    if (s_npIdleBadge) {
        lv_obj_set_hidden(s_npIdleBadge, dsc != nullptr);
    }
}

void ui_grid_apply_theme() {
    const auto &p = theme::current();
    if (s_scr) lv_obj_set_style_bg_color(s_scr, lv_color_hex(p.bgCanvas), 0);
    if (s_navRail) {
        lv_obj_set_style_bg_color(s_navRail, lv_color_hex(p.bgBar), 0);
        lv_obj_set_style_border_color(s_navRail, lv_color_hex(p.borderMuted), 0);
    }
    if (s_settingsBtn) {
        lv_obj_set_style_bg_color(s_settingsBtn, lv_color_hex(p.bgCard), 0);
        lv_obj_set_style_border_color(s_settingsBtn, lv_color_hex(p.borderMuted), 0);
    }
    if (s_settingsIcon) {
        lv_obj_set_style_text_color(s_settingsIcon, lv_color_hex(p.textMuted), 0);
    }
    updateNavRailAppearance();

    if (s_homeTitle)     lv_obj_set_style_text_color(s_homeTitle, lv_color_hex(p.textPrimary), 0);
    if (s_homeRecentHdr) lv_obj_set_style_text_color(s_homeRecentHdr, lv_color_hex(p.textMuted), 0);
    if (s_homeSeriesHdr) lv_obj_set_style_text_color(s_homeSeriesHdr, lv_color_hex(p.textMuted), 0);
    if (s_homeSeeAllBtn) lv_obj_set_style_bg_color(s_homeSeeAllBtn, lv_color_hex(p.bgElevated), 0);
    if (s_homeSeeAllLbl) lv_obj_set_style_text_color(s_homeSeeAllLbl, lv_color_hex(p.textPrimary), 0);
    for (int i = 0; i < kHomeSlots; i++) {
        if (s_homeRecentImg[i]) lv_obj_set_style_bg_color(s_homeRecentImg[i], lv_color_hex(p.bgElevated), 0);
        if (s_homeRecentLbl[i]) lv_obj_set_style_text_color(s_homeRecentLbl[i], lv_color_hex(p.textPrimary), 0);
        if (s_homeSeriesWrap[i]) {
            lv_obj_set_style_bg_color(s_homeSeriesWrap[i], lv_color_hex(p.bgCard), 0);
            lv_obj_set_style_border_color(s_homeSeriesWrap[i], lv_color_hex(p.borderMuted), 0);
            lv_obj_set_style_border_color(s_homeSeriesWrap[i], lv_color_hex(p.accentSecondary), LV_STATE_PRESSED);
        }
        if (s_homeSeriesFrontImg[i]) lv_obj_set_style_bg_color(s_homeSeriesFrontImg[i], lv_color_hex(p.bgElevated), 0);
        if (s_homeSeriesTitle[i])    lv_obj_set_style_text_color(s_homeSeriesTitle[i], lv_color_hex(p.textPrimary), 0);
        if (s_homeSeriesSub[i])      lv_obj_set_style_text_color(s_homeSeriesSub[i], lv_color_hex(p.textMuted), 0);
    }

    for (int i = 0; i < PAGE_SIZE; i++) {
        if (s_slotImg[i]) lv_obj_set_style_bg_color(s_slotImg[i], lv_color_hex(p.bgElevated), 0);
        if (s_slotLbl[i]) lv_obj_set_style_text_color(s_slotLbl[i], lv_color_hex(p.textPrimary), 0);
    }
    if (s_emptyBox) {
        lv_obj_set_style_bg_color(s_emptyBox, lv_color_hex(p.bgBar), 0);
        lv_obj_set_style_border_color(s_emptyBox, lv_color_hex(p.borderMuted), 0);
    }
    if (s_emptyLbl)   lv_obj_set_style_text_color(s_emptyLbl, lv_color_hex(p.textPrimary), 0);
    if (s_showAllBtn) lv_obj_set_style_bg_color(s_showAllBtn, lv_color_hex(p.accentPrimary), 0);
    if (s_railBubble) {
        lv_obj_set_style_bg_color(s_railBubble, lv_color_hex(p.accentPrimary), 0);
        lv_obj_set_style_border_color(s_railBubble, lv_color_hex(p.accentPrimary), 0);
    }

    if (s_browseLeftList) {
        lv_obj_set_style_bg_color(s_browseLeftList, lv_color_hex(p.bgBar), 0);
        lv_obj_set_style_border_color(s_browseLeftList, lv_color_hex(p.borderMuted), 0);
    }
    if (s_browseRightTitle) lv_obj_set_style_text_color(s_browseRightTitle, lv_color_hex(p.textPrimary), 0);
    if (s_browseRightFilterBtn) lv_obj_set_style_bg_color(s_browseRightFilterBtn, lv_color_hex(p.accentPrimary), 0);
    refreshBrowseView();

    if (s_botDock) lv_obj_set_style_bg_color(s_botDock, lv_color_hex(p.bgCanvas), 0);
    if (s_sortBtn) {
        lv_obj_set_style_bg_color(s_sortBtn, lv_color_hex(p.bgElevated), 0);
        lv_obj_set_style_border_color(s_sortBtn, lv_color_hex(p.borderMuted), 0);
    }
    if (s_sortLbl)  lv_obj_set_style_text_color(s_sortLbl, lv_color_hex(p.textPrimary), 0);
    if (s_prevBtn)  lv_obj_set_style_bg_color(s_prevBtn, lv_color_hex(p.bgElevated), 0);
    if (s_prevLbl)  lv_obj_set_style_text_color(s_prevLbl, lv_color_hex(p.textPrimary), 0);
    if (s_nextBtn)  lv_obj_set_style_bg_color(s_nextBtn, lv_color_hex(p.bgElevated), 0);
    if (s_nextLbl)  lv_obj_set_style_text_color(s_nextLbl, lv_color_hex(p.textPrimary), 0);

    if (s_npPill) {
        lv_obj_set_style_bg_color(s_npPill, lv_color_hex(p.bgBar), 0);
        lv_obj_set_style_border_color(s_npPill, lv_color_hex(p.borderMuted), 0);
    }
    if (s_npImg)       lv_obj_set_style_bg_color(s_npImg, lv_color_hex(p.bgCard), 0);
    if (s_npIdleBadge) lv_obj_set_style_bg_color(s_npIdleBadge, lv_color_hex(p.bgElevated), 0);
    if (s_npIdleIcon)  lv_obj_set_style_text_color(s_npIdleIcon, lv_color_hex(p.textMuted), 0);
    if (s_npTitleLbl)  lv_obj_set_style_text_color(s_npTitleLbl, lv_color_hex(p.textPrimary), 0);
    if (s_npPlayerLbl) lv_obj_set_style_text_color(s_npPlayerLbl, lv_color_hex(p.textMuted), 0);
    if (s_statusLbl)   lv_obj_set_style_text_color(s_statusLbl, lv_color_hex(p.textMuted), 0);

    ui_grid_update_filter_buttons();
    updateTileActiveBorders();
    updatePaginationWidgets();
    updateRailAppearance();
    ui_grid_update_now_playing();
}

void ui_grid_set_status(const char *text) {
    if (s_statusLbl) lv_label_set_text(s_statusLbl, text ? text : "");
}

void ui_grid_on_covers_ready(bool batchDone) {
    for (int i = 0; i < kHomeSlots; i++) {
        rebindCoverIfMissing(s_homeRecentImg[i], s_homeRecentIds[i], THUMB_SIZE);
        rebindCoverIfMissing(s_homeSeriesFrontImg[i], s_homeSeriesFrontIds[i], 104);
        rebindCoverIfMissing(s_homeSeriesBackImg[i], s_homeSeriesBackIds[i], 92);
    }

    size_t leftCount = std::min(s_browseLeftImgs.size(), s_browseLeftCardIds.size());
    for (size_t i = 0; i < leftCount; i++) {
        rebindCoverIfMissing(s_browseLeftImgs[i], s_browseLeftCardIds[i], 44);
    }

    size_t rightCount = std::min(s_browseRightImgs.size(), s_browseGridCardIds.size());
    for (size_t i = 0; i < rightCount; i++) {
        rebindCoverIfMissing(s_browseRightImgs[i], s_browseGridCardIds[i], 144);
    }

    for (int i = 0; i < PAGE_SIZE; i++) {
        if (!s_slotImg[i] || s_slotId[i].empty() || lv_image_get_src(s_slotImg[i]) != nullptr) {
            continue;
        }
        const lv_image_dsc_t *dsc = cover_cache_get_dsc(s_slotId[i]);
        if (dsc) {
            lv_image_cache_drop(dsc);
            lv_image_set_src(s_slotImg[i], dsc);
            lv_obj_invalidate(s_slotImg[i]);
        }
    }

    ui_grid_update_now_playing();
    ui_modals_on_covers_ready();

    if (cover_cache_count() > COVER_CACHE_MAX_RESIDENT) {
        for (int i = 0; i < kHomeSlots; i++) {
            if (!s_homeRecentIds[i].empty())      cover_cache_get_dsc(s_homeRecentIds[i]);
            if (!s_homeSeriesFrontIds[i].empty()) cover_cache_get_dsc(s_homeSeriesFrontIds[i]);
            if (!s_homeSeriesBackIds[i].empty())  cover_cache_get_dsc(s_homeSeriesBackIds[i]);
        }
        for (const std::string &id : s_browseGridCardIds) {
            if (!id.empty()) cover_cache_get_dsc(id);
        }
        for (const std::string &id : s_browseLeftCardIds) {
            if (!id.empty()) cover_cache_get_dsc(id);
        }
        int keepStart = std::max(0, (g_app.currentPage - 1) * PAGE_SIZE);
        int keepEnd   = std::min((int)g_app.visibleCardIdx.size(), (g_app.currentPage + 2) * PAGE_SIZE);
        cover_cache_evict(keepStart, keepEnd, ui_grid_detach_cover_dsc);
    }

    if (batchDone && !ui_grid_is_loading()) {
        ui_grid_set_status("Ready");
    }
}

void ui_grid_on_page_covers_ready(int page) {
    s_loading = false;
    if (page == g_app.currentPage) {
        int start = page * PAGE_SIZE;
        int count = std::min((int)g_app.visibleCardIdx.size() - start, PAGE_SIZE);
        for (int i = 0; i < count; i++) {
            const CardMeta *c = app_state_visible_card(start + i);
            if (!c || !s_slotImg[i] || s_slotId[i] != c->id) continue;
            const lv_image_dsc_t *dsc = cover_cache_get_dsc(c->id);
            if (dsc) {
                lv_image_cache_drop(dsc);
                lv_image_set_src(s_slotImg[i], nullptr);
                lv_image_set_src(s_slotImg[i], dsc);
                lv_obj_invalidate(s_slotImg[i]);
            }
        }
        ui_grid_set_status("Ready");
        ui_grid_update_now_playing();
    }
    ui_grid_on_covers_ready(false);
    if (s_pendingPage >= 0) {
        int next = s_pendingPage;
        s_pendingPage = -1;
        ui_grid_load_page(next, s_lastNavDir);
    }
}

bool ui_grid_is_loading() {
    if (s_loading) {
        uint64_t now = (uint64_t)(esp_timer_get_time() / 1000ULL);
        if (now > s_loadingStartMs + 15000ULL) {
            ESP_LOGW(TAG, "cover load timed out; clearing loading guard");
            s_loading = false;
        }
    }
    return s_loading;
}
bool ui_grid_has_pending_page() { return s_pendingPage >= 0; }

// ---------- Event Handlers ----------

static void toggleSource(const char *src) {
    std::string next = (src && src[0]) ? src : "";
    g_app.currentSource = (g_app.currentSource == next) ? "" : next;
    g_app.currentAuthor.clear();
    g_app.currentSeries.clear();
    ui_grid_show_tab(kTabLibrary);
    ui_grid_apply_view(0);
}

static void onAllFilterClick(lv_event_t *) {
    g_app.currentSource.clear();
    g_app.currentAuthor.clear();
    g_app.currentSeries.clear();
    ui_grid_show_tab(kTabLibrary);
    ui_grid_apply_view(0);
}

static void onPrevClick(lv_event_t *) {
    flashBtn(s_prevBtn);
    int cur = (s_pendingPage >= 0) ? s_pendingPage : g_app.currentPage;
    if (cur <= 0) return;
    ui_grid_go_to_page(cur - 1, -1);
}

static void onNextClick(lv_event_t *) {
    flashBtn(s_nextBtn);
    int total = app_state_max_page();
    int cur = (s_pendingPage >= 0) ? s_pendingPage : g_app.currentPage;
    if (cur + 1 >= total) return;
    ui_grid_go_to_page(cur + 1, 1);
}

static void onGridGesture(lv_event_t *) {
    lv_indev_t *indev = lv_indev_active();
    if (!indev) return;
    lv_dir_t dir = lv_indev_get_gesture_dir(indev);
    if (dir == LV_DIR_LEFT) {
        onNextClick(nullptr);
    } else if (dir == LV_DIR_RIGHT) {
        onPrevClick(nullptr);
    }
}

static void jumpToLetter(char want) {
    if (g_app.visibleCardIdx.empty() || !isRailEnabledForView()) return;
    int target = -1;
    bool desc = (g_app.currentSort == "title_desc");
    for (int i = 0; i < (int)g_app.visibleCardIdx.size(); i++) {
        const CardMeta *c = app_state_visible_card(i);
        if (!c) continue;
        char ch = sortEntryLetter(*c);
        if ((!desc && ch >= want) || (desc && ch <= want && ch >= 'A')) {
            target = i;
            break;
        }
    }
    if (target < 0) target = (int)g_app.visibleCardIdx.size() - 1;
    int page = target / PAGE_SIZE;
    int dir = (page >= g_app.currentPage) ? 1 : -1;
    if (page != g_app.currentPage) {
        ui_grid_go_to_page(page, dir);
    }
}

static void showRailBubble(char letter, int yCenter) {
    if (!s_railBubble || !s_railBubbleLbl) return;
    char s[2] = { letter, 0 };
    lv_label_set_text(s_railBubbleLbl, s);
    int clampedY = std::max(kLibHdrH + 6, std::min(kContentH - 78, yCenter - 36));
    lv_obj_set_pos(s_railBubble, BOARD_LCD_H_RES - kAzRailW - 82, clampedY);
    lv_obj_set_hidden(s_railBubble, false);
}

static void onRailTouch(lv_event_t *e) {
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        s_lastRailLetter = 0;
        if (s_railBubble) lv_obj_set_hidden(s_railBubble, true);
        return;
    }
    lv_indev_t *indev = lv_indev_active();
    if (!indev) return;
    lv_point_t pt;
    lv_indev_get_point(indev, &pt);
    int relY = std::max(0, std::min(kGridH - 1, (int)pt.y - kLibHdrH));
    int idx = std::max(0, std::min(25, (relY * 26) / kGridH));
    char letter = (char)('A' + idx);
    showRailBubble(letter, (int)pt.y);
    if (letter != s_lastRailLetter) {
        s_lastRailLetter = letter;
        jumpToLetter(letter);
    }
}

static void onSortCycle(lv_event_t *) {
    if (g_app.currentSort == "title")           g_app.currentSort = "title_desc";
    else if (g_app.currentSort == "title_desc") g_app.currentSort = "author";
    else if (g_app.currentSort == "author")     g_app.currentSort = "series";
    else                                        g_app.currentSort = "title";
    app_state_save_ui();
    ui_grid_apply_view(0);
}

static void onDevTapZone(lv_event_t *) {
    uint64_t now = (uint64_t)lv_tick_get();
    for (int i = 0; i < 4; i++) s_devTapTimes[i] = s_devTapTimes[i + 1];
    s_devTapTimes[4] = now;
    if (s_devTapTimes[0] && (now - s_devTapTimes[0] < 2000)) {
        memset(s_devTapTimes, 0, sizeof(s_devTapTimes));
        ui_modals_open_dev();
    }
}

static void onQuickPlayPause(lv_event_t *) {
    if (g_app.nowPlayingId.empty()) return;
    ui_note_local_playback_action();
    if (g_app.isPlaying) {
        net_pause();
        g_app.isPlaying = false;
    } else {
        net_resume();
        g_app.isPlaying = true;
    }
    ui_grid_update_now_playing();
}

static lv_obj_t *makeFilterChip(lv_obj_t *parent, const char *text,
                                lv_event_cb_t cb, lv_obj_t **outLbl = nullptr,
                                void *userData = nullptr) {
    const auto &p = theme::current();
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_size(b, LV_SIZE_CONTENT, 38);
    lv_obj_set_style_bg_color(b, lv_color_hex(p.bgElevated), 0);
    lv_obj_set_style_radius(b, 19, 0);
    lv_obj_set_style_border_width(b, 0, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_pad_hor(b, 14, 0);
    lv_obj_set_style_pad_ver(b, 0, 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, userData);

    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(p.textPrimary), 0);
    lv_obj_center(l);
    if (outLbl) *outLbl = l;
    return b;
}

// ---------- Construction ----------

void ui_grid_create(lv_obj_t *scr) {
    s_scr = scr;
    const auto &p = theme::current();
    lv_obj_set_style_bg_color(scr, lv_color_hex(p.bgCanvas), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_set_scrollable(scr, false);
    lv_obj_set_style_pad_all(scr, 0, 0);

    // ---- 1. Left Material 3 Navigation Rail (96 x 600) ----
    s_navRail = lv_obj_create(scr);
    lv_obj_set_size(s_navRail, kNavRailW, BOARD_LCD_V_RES);
    lv_obj_align(s_navRail, LV_ALIGN_TOP_LEFT, 0, 0);
    lv_obj_set_style_bg_color(s_navRail, lv_color_hex(p.bgBar), 0);
    lv_obj_set_style_bg_opa(s_navRail, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_navRail, 0, 0);
    lv_obj_set_style_border_width(s_navRail, 1, 0);
    lv_obj_set_style_border_side(s_navRail, LV_BORDER_SIDE_RIGHT, 0);
    lv_obj_set_style_border_color(s_navRail, lv_color_hex(p.borderMuted), 0);
    lv_obj_set_style_pad_all(s_navRail, 0, 0);
    lv_obj_set_scrollable(s_navRail, false);

    struct RailSpec { const char *icon; const char *label; int tab; };
    static const RailSpec kSpecs[4] = {
        { LV_SYMBOL_HOME,      "Home",    kTabHome },
        { LV_SYMBOL_DIRECTORY, "Library", kTabLibrary },
        { LV_SYMBOL_LIST,      "Series",  kTabSeries },
        { LV_SYMBOL_EDIT,      "Authors", kTabAuthors },
    };
    for (int i = 0; i < 4; i++) {
        lv_obj_t *btn = lv_button_create(s_navRail);
        lv_obj_set_size(btn, 80, 76);
        lv_obj_set_pos(btn, 8, 24 + i * 90);
        lv_obj_set_style_bg_opa(btn, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(btn, 0, 0);
        lv_obj_set_style_shadow_width(btn, 0, 0);
        lv_obj_set_style_pad_all(btn, 0, 0);
        lv_obj_set_user_data(btn, (void *)(intptr_t)kSpecs[i].tab);
        lv_obj_add_event_cb(btn, [](lv_event_t *e) {
            int t = (int)(intptr_t)lv_obj_get_user_data((lv_obj_t *)lv_event_get_target(e));
            ui_grid_show_tab(t);
        }, LV_EVENT_CLICKED, nullptr);

        lv_obj_t *pill = lv_obj_create(btn);
        lv_obj_set_size(pill, 64, 38);
        lv_obj_align(pill, LV_ALIGN_TOP_MID, 0, 6);
        lv_obj_set_style_radius(pill, 19, 0);
        lv_obj_set_style_pad_all(pill, 0, 0);
        lv_obj_set_scrollable(pill, false);
        lv_obj_set_clickable(pill, false);

        lv_obj_t *ico = lv_label_create(pill);
        lv_label_set_text(ico, kSpecs[i].icon);
        lv_obj_set_style_text_font(ico, &lv_font_montserrat_18, 0);
        lv_obj_center(ico);
        lv_obj_set_clickable(ico, false);

        lv_obj_t *lbl = lv_label_create(btn);
        lv_label_set_text(lbl, kSpecs[i].label);
        lv_obj_set_width(lbl, 80);
        lv_obj_set_style_text_align(lbl, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_font(lbl, &lv_font_montserrat_12, 0);
        lv_obj_align(lbl, LV_ALIGN_BOTTOM_MID, 0, -4);
        lv_obj_set_clickable(lbl, false);

        s_navBtn[i]  = btn;
        s_navPill[i] = pill;
        s_navIcon[i] = ico;
        s_navLbl[i]  = lbl;
    }

    s_settingsBtn = lv_button_create(s_navRail);
    lv_obj_set_size(s_settingsBtn, 52, 52);
    lv_obj_align(s_settingsBtn, LV_ALIGN_BOTTOM_MID, 0, -20);
    lv_obj_set_style_radius(s_settingsBtn, 26, 0);
    lv_obj_set_style_bg_color(s_settingsBtn, lv_color_hex(p.bgCard), 0);
    lv_obj_set_style_border_width(s_settingsBtn, 1, 0);
    lv_obj_set_style_border_color(s_settingsBtn, lv_color_hex(p.borderMuted), 0);
    lv_obj_set_style_shadow_width(s_settingsBtn, 0, 0);
    lv_obj_set_style_pad_all(s_settingsBtn, 0, 0);
    lv_obj_add_event_cb(s_settingsBtn, [](lv_event_t *) { ui_modals_open_settings(); }, LV_EVENT_CLICKED, nullptr);

    s_settingsIcon = lv_label_create(s_settingsBtn);
    lv_label_set_text(s_settingsIcon, LV_SYMBOL_SETTINGS);
    lv_obj_set_style_text_font(s_settingsIcon, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(s_settingsIcon, lv_color_hex(p.textMuted), 0);
    lv_obj_center(s_settingsIcon);
    lv_obj_set_clickable(s_settingsIcon, false);

    // ---- 2. Editorial Home View (928 x 524) ----
    s_homeView = lv_obj_create(scr);
    lv_obj_set_size(s_homeView, kContentW, kContentH);
    lv_obj_set_pos(s_homeView, kContentX, 0);
    lv_obj_set_style_bg_opa(s_homeView, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_homeView, 0, 0);
    lv_obj_set_style_pad_all(s_homeView, 0, 0);
    lv_obj_set_scrollable(s_homeView, false);

    s_homeTitle = lv_label_create(s_homeView);
    lv_label_set_text(s_homeTitle, "Home");
    lv_obj_set_pos(s_homeTitle, 20, 14);
    lv_obj_set_style_text_font(s_homeTitle, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(s_homeTitle, lv_color_hex(p.textPrimary), 0);

    s_homeRecentHdr = lv_label_create(s_homeView);
    lv_label_set_text(s_homeRecentHdr, "Jump Back In");
    lv_obj_set_pos(s_homeRecentHdr, 20, 56);
    lv_obj_set_style_text_font(s_homeRecentHdr, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(s_homeRecentHdr, lv_color_hex(theme::kTextMuted), 0);

    for (int i = 0; i < kHomeSlots; i++) {
        lv_obj_t *wrap = lv_obj_create(s_homeView);
        lv_obj_set_size(wrap, 204, 206);
        lv_obj_set_pos(wrap, 20 + i * 224, 84);
        lv_obj_set_style_bg_opa(wrap, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(wrap, 0, 0);
        lv_obj_set_style_pad_all(wrap, 0, 0);
        lv_obj_set_scrollable(wrap, false);
        lv_obj_set_clickable(wrap, true);
        lv_obj_set_hidden(wrap, true);
        lv_obj_set_user_data(wrap, (void *)(intptr_t)i);

        lv_obj_t *frame = lv_obj_create(wrap);
        lv_obj_set_size(frame, 166, 166);
        lv_obj_align(frame, LV_ALIGN_TOP_MID, 0, 0);
        lv_obj_set_style_bg_opa(frame, LV_OPA_TRANSP, 0);
        lv_obj_set_style_radius(frame, 16, 0);
        lv_obj_set_style_border_width(frame, 3, 0);
        lv_obj_set_style_border_opa(frame, LV_OPA_TRANSP, 0);
        lv_obj_set_style_pad_all(frame, 0, 0);
        lv_obj_set_scrollable(frame, false);
        lv_obj_set_clickable(frame, false);

        lv_obj_t *img = lv_image_create(frame);
        lv_obj_set_size(img, THUMB_SIZE, THUMB_SIZE);
        lv_obj_set_style_bg_color(img, lv_color_hex(theme::kBgElevated), 0);
        lv_obj_set_style_bg_opa(img, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(img, 13, 0);
        lv_obj_set_style_clip_corner(img, true, 0);
        lv_obj_center(img);
        lv_obj_set_clickable(img, false);

        lv_obj_t *lbl = lv_label_create(wrap);
        lv_label_set_long_mode(lbl, LV_LABEL_LONG_DOT);
        lv_obj_set_size(lbl, 196, 36);
        lv_obj_set_style_text_align(lbl, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_font(lbl, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(lbl, lv_color_hex(theme::kTextPrimary), 0);
        lv_obj_align(lbl, LV_ALIGN_BOTTOM_MID, 0, 0);
        lv_obj_set_clickable(lbl, false);

        lv_obj_add_event_cb(wrap, [](lv_event_t *e) {
            int idx = (int)(intptr_t)lv_obj_get_user_data((lv_obj_t *)lv_event_get_target(e));
            if (idx >= 0 && idx < kHomeSlots && !s_homeRecentIds[idx].empty()) {
                std::string cid = s_homeRecentIds[idx];
                ui_detail_open(cid, app_state_title_for_id(cid));
            }
        }, LV_EVENT_CLICKED, nullptr);
        lv_obj_add_event_cb(wrap, [](lv_event_t *e) {
            int idx = (int)(intptr_t)lv_obj_get_user_data((lv_obj_t *)lv_event_get_target(e));
            if (idx >= 0 && idx < kHomeSlots && !s_homeRecentIds[idx].empty()) {
                ui_play_card_now(s_homeRecentIds[idx]);
            }
        }, LV_EVENT_LONG_PRESSED, nullptr);

        s_homeRecentWrap[i]  = wrap;
        s_homeRecentFrame[i] = frame;
        s_homeRecentImg[i]   = img;
        s_homeRecentLbl[i]   = lbl;
    }

    s_homeSeriesHdr = lv_label_create(s_homeView);
    lv_label_set_text(s_homeSeriesHdr, "Favourite Series");
    lv_obj_set_pos(s_homeSeriesHdr, 20, 302);
    lv_obj_set_style_text_font(s_homeSeriesHdr, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(s_homeSeriesHdr, lv_color_hex(theme::kTextMuted), 0);

    s_homeSeeAllBtn = lv_button_create(s_homeView);
    lv_obj_set_size(s_homeSeeAllBtn, 108, 30);
    lv_obj_set_pos(s_homeSeeAllBtn, 800, 296);
    lv_obj_set_style_bg_color(s_homeSeeAllBtn, lv_color_hex(p.bgElevated), 0);
    lv_obj_set_style_radius(s_homeSeeAllBtn, 15, 0);
    lv_obj_set_style_shadow_width(s_homeSeeAllBtn, 0, 0);
    lv_obj_add_event_cb(s_homeSeeAllBtn, [](lv_event_t *) {
        ui_grid_show_tab(s_homeRow2IsCards ? kTabLibrary : kTabSeries);
    }, LV_EVENT_CLICKED, nullptr);
    s_homeSeeAllLbl = lv_label_create(s_homeSeeAllBtn);
    lv_label_set_text(s_homeSeeAllLbl, "See All  " LV_SYMBOL_RIGHT);
    lv_obj_set_style_text_font(s_homeSeeAllLbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(s_homeSeeAllLbl, lv_color_hex(p.textPrimary), 0);
    lv_obj_center(s_homeSeeAllLbl);

    for (int i = 0; i < kHomeSlots; i++) {
        lv_obj_t *card = lv_obj_create(s_homeView);
        lv_obj_set_size(card, 204, 178);
        lv_obj_set_pos(card, 20 + i * 224, 332);
        lv_obj_set_style_bg_color(card, lv_color_hex(theme::kBgCard), 0);
        lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(card, 1, 0);
        lv_obj_set_style_border_color(card, lv_color_hex(theme::kBorderMuted), 0);
        lv_obj_set_style_border_color(card, lv_color_hex(theme::kAccentPurple), LV_STATE_PRESSED);
        lv_obj_set_style_radius(card, 16, 0);
        lv_obj_set_style_pad_all(card, 0, 0);
        lv_obj_set_scrollable(card, false);
        lv_obj_set_clickable(card, true);
        lv_obj_set_hidden(card, true);
        lv_obj_set_user_data(card, (void *)(intptr_t)i);

        lv_obj_t *backImg = lv_image_create(card);
        lv_obj_set_size(backImg, 92, 92);
        lv_obj_set_pos(backImg, 66, 12);
        lv_obj_set_style_radius(backImg, 10, 0);
        lv_obj_set_style_clip_corner(backImg, true, 0);
        lv_obj_set_style_opa(backImg, LV_OPA_80, 0);
        lv_obj_set_clickable(backImg, false);

        lv_obj_t *frontImg = lv_image_create(card);
        lv_obj_set_size(frontImg, 104, 104);
        lv_obj_set_pos(frontImg, 44, 16);
        lv_obj_set_style_bg_color(frontImg, lv_color_hex(theme::kBgElevated), 0);
        lv_obj_set_style_bg_opa(frontImg, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(frontImg, 12, 0);
        lv_obj_set_style_clip_corner(frontImg, true, 0);
        lv_obj_set_clickable(frontImg, false);

        lv_obj_t *title = lv_label_create(card);
        lv_label_set_long_mode(title, LV_LABEL_LONG_DOT);
        lv_obj_set_width(title, 184);
        lv_obj_set_height(title, lv_font_get_line_height(&lv_font_montserrat_14));  // 1 line, then "..."
        lv_obj_set_style_text_align(title, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_font(title, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(title, lv_color_white(), 0);
        lv_obj_align(title, LV_ALIGN_BOTTOM_MID, 0, -24);
        lv_obj_set_clickable(title, false);

        lv_obj_t *sub = lv_label_create(card);
        lv_label_set_long_mode(sub, LV_LABEL_LONG_DOT);
        lv_obj_set_width(sub, 184);
        lv_obj_set_height(sub, lv_font_get_line_height(&lv_font_montserrat_12));
        lv_obj_set_style_text_align(sub, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_font(sub, &lv_font_montserrat_12, 0);
        lv_obj_set_style_text_color(sub, lv_color_hex(theme::kTextMuted), 0);
        lv_obj_align(sub, LV_ALIGN_BOTTOM_MID, 0, -6);
        lv_obj_set_clickable(sub, false);

        lv_obj_add_event_cb(card, [](lv_event_t *e) {
            int idx = (int)(intptr_t)lv_obj_get_user_data((lv_obj_t *)lv_event_get_target(e));
            if (idx < 0 || idx >= kHomeSlots || s_homeSeriesNames[idx].empty()) return;
            if (s_homeRow2IsCards) {
                std::string cid = s_homeSeriesNames[idx];
                ui_detail_open(cid, app_state_title_for_id(cid));
            } else {
                s_activeTab = kTabSeries;
                updateNavRailAppearance();
                if (s_homeView)       lv_obj_set_hidden(s_homeView, true);
                if (s_libraryView)    lv_obj_set_hidden(s_libraryView, true);
                if (s_browseView)     lv_obj_set_hidden(s_browseView, false);
                if (s_libBotControls) lv_obj_set_hidden(s_libBotControls, true);
                s_browseSelectedIdx = idx;
                refreshBrowseView();
            }
        }, LV_EVENT_CLICKED, nullptr);

        s_homeSeriesWrap[i]     = card;
        s_homeSeriesBackImg[i]  = backImg;
        s_homeSeriesFrontImg[i] = frontImg;
        s_homeSeriesTitle[i]    = title;
        s_homeSeriesSub[i]      = sub;
    }

    // ---- 3. Library View (928 x 524) ----
    s_libraryView = lv_obj_create(scr);
    lv_obj_set_size(s_libraryView, kContentW, kContentH);
    lv_obj_set_pos(s_libraryView, kContentX, 0);
    lv_obj_set_style_bg_opa(s_libraryView, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_libraryView, 0, 0);
    lv_obj_set_style_pad_all(s_libraryView, 0, 0);
    lv_obj_set_scrollable(s_libraryView, false);
    lv_obj_set_hidden(s_libraryView, true);

    lv_obj_t *chipBar = lv_obj_create(s_libraryView);
    lv_obj_set_size(chipBar, 770, 44);
    lv_obj_set_pos(chipBar, 16, 10);
    lv_obj_set_style_bg_opa(chipBar, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(chipBar, 0, 0);
    lv_obj_set_style_pad_all(chipBar, 0, 0);
    lv_obj_set_style_pad_column(chipBar, 8, 0);
    lv_obj_set_flex_flow(chipBar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(chipBar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scrollable(chipBar, false);

    s_allBtn       = makeFilterChip(chipBar, "All", onAllFilterClick, &s_allLbl);
    s_recentBtn    = makeFilterChip(chipBar, LV_SYMBOL_PLAY " Recent", [](lv_event_t *) { toggleSource("recent"); }, &s_recentLbl);
    s_newBtn       = makeFilterChip(chipBar, LV_SYMBOL_PLUS " New", [](lv_event_t *) { toggleSource("new"); }, &s_newLbl);
    s_creativeBtn  = makeFilterChip(chipBar, LV_SYMBOL_EDIT " Creative", [](lv_event_t *) { toggleSource("creative"); }, &s_creativeLbl);
    s_purchasedBtn = makeFilterChip(chipBar, "Purchased", [](lv_event_t *) { toggleSource("purchased"); }, &s_purchasedLbl);
    s_podcastsBtn  = makeFilterChip(chipBar, LV_SYMBOL_AUDIO " Podcasts", [](lv_event_t *) { toggleSource("podcasts"); }, &s_podcastsLbl);

    s_filterChip = lv_button_create(chipBar);
    lv_obj_set_size(s_filterChip, LV_SIZE_CONTENT, 38);
    lv_obj_set_style_max_width(s_filterChip, 190, 0);
    lv_obj_set_style_bg_color(s_filterChip, lv_color_hex(theme::kAccentPurple), 0);
    lv_obj_set_style_radius(s_filterChip, 19, 0);
    lv_obj_set_style_border_width(s_filterChip, 0, 0);
    lv_obj_set_style_shadow_width(s_filterChip, 0, 0);
    lv_obj_set_style_pad_hor(s_filterChip, 14, 0);
    lv_obj_set_style_pad_ver(s_filterChip, 0, 0);
    lv_obj_set_hidden(s_filterChip, true);
    lv_obj_add_event_cb(s_filterChip, [](lv_event_t *) {
        g_app.currentAuthor.clear();
        g_app.currentSeries.clear();
        ui_grid_apply_view(0);
    }, LV_EVENT_CLICKED, nullptr);
    s_filterChipLbl = lv_label_create(s_filterChip);
    lv_label_set_long_mode(s_filterChipLbl, LV_LABEL_LONG_DOT);
    lv_obj_set_style_max_width(s_filterChipLbl, 162, 0);
    lv_obj_set_style_text_font(s_filterChipLbl, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_filterChipLbl, lv_color_white(), 0);
    lv_obj_center(s_filterChipLbl);

    // Frameless 5x2 Grid (880 x 460)
    s_grid = lv_obj_create(s_libraryView);
    lv_obj_set_size(s_grid, kGridW, kGridH);
    lv_obj_set_pos(s_grid, 2, kLibHdrH);
    lv_obj_set_style_bg_opa(s_grid, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_grid, 0, 0);
    lv_obj_set_style_pad_all(s_grid, 0, 0);
    lv_obj_set_scrollable(s_grid, false);
    lv_obj_set_gesture_bubble(s_grid, false);
    lv_obj_add_event_cb(s_grid, onGridGesture, LV_EVENT_GESTURE, nullptr);

    const int cellW = kGridW / GRID_COLS;  // 176
    const int cellH = kGridH / GRID_ROWS;  // 230

    for (int i = 0; i < PAGE_SIZE; i++) {
        int col = i % GRID_COLS;
        int row = i / GRID_COLS;

        lv_obj_t *cont = lv_obj_create(s_grid);
        lv_obj_set_size(cont, cellW - 4, cellH - 8);  // 172 x 222
        lv_obj_set_pos(cont, col * cellW + 2, row * cellH + 4);
        lv_obj_set_style_bg_opa(cont, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(cont, 0, 0);
        lv_obj_set_style_pad_all(cont, 0, 0);
        lv_obj_set_scrollable(cont, false);
        lv_obj_set_clickable(cont, true);
        lv_obj_set_gesture_bubble(cont, true);
        lv_obj_set_hidden(cont, true);

        lv_obj_t *frame = lv_obj_create(cont);
        lv_obj_set_size(frame, 166, 166);
        lv_obj_align(frame, LV_ALIGN_TOP_MID, 0, 0);
        lv_obj_set_style_bg_opa(frame, LV_OPA_TRANSP, 0);
        lv_obj_set_style_radius(frame, 16, 0);
        lv_obj_set_style_border_width(frame, 3, 0);
        lv_obj_set_style_border_opa(frame, LV_OPA_TRANSP, 0);
        lv_obj_set_style_pad_all(frame, 0, 0);
        lv_obj_set_scrollable(frame, false);
        lv_obj_set_clickable(frame, false);

        lv_obj_t *img = lv_image_create(frame);
        lv_obj_set_size(img, THUMB_SIZE, THUMB_SIZE);
        lv_obj_set_style_bg_color(img, lv_color_hex(theme::kBgElevated), 0);
        lv_obj_set_style_bg_opa(img, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(img, 13, 0);
        lv_obj_set_style_clip_corner(img, true, 0);
        lv_obj_center(img);
        lv_obj_set_clickable(img, false);

        lv_obj_t *lbl = lv_label_create(cont);
        lv_label_set_long_mode(lbl, LV_LABEL_LONG_DOT);
        lv_obj_set_size(lbl, 164, 38);
        lv_obj_set_style_text_color(lbl, lv_color_hex(theme::kTextPrimary), 0);
        lv_obj_set_style_text_align(lbl, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_font(lbl, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_line_space(lbl, 1, 0);
        lv_obj_align(lbl, LV_ALIGN_BOTTOM_MID, 0, -2);
        lv_obj_set_clickable(lbl, false);

        lv_obj_t *badge = lv_label_create(cont);
        lv_label_set_text(badge, "#1");
        lv_obj_set_style_bg_color(badge, lv_color_hex(theme::kAccentGreen), 0);
        lv_obj_set_style_bg_opa(badge, LV_OPA_COVER, 0);
        lv_obj_set_style_text_color(badge, lv_color_white(), 0);
        lv_obj_set_style_text_font(badge, &lv_font_montserrat_12, 0);
        lv_obj_set_style_pad_hor(badge, 7, 0);
        lv_obj_set_style_pad_ver(badge, 3, 0);
        lv_obj_set_style_radius(badge, 8, 0);
        lv_obj_align_to(badge, frame, LV_ALIGN_TOP_RIGHT, -6, 6);
        lv_obj_set_hidden(badge, true);

        s_slotFrame[i] = frame;
        s_slotImg[i]   = img;
        s_slotLbl[i]   = lbl;
        s_slotBadge[i] = badge;

        lv_obj_add_event_cb(cont, [](lv_event_t *e) {
            lv_obj_t *obj = (lv_obj_t *)lv_event_get_target(e);
            int idx = -1;
            for (int k = 0; k < PAGE_SIZE; k++) {
                if (lv_obj_get_child(s_grid, k) == obj) { idx = k; break; }
            }
            if (idx >= 0 && !s_slotId[idx].empty()) {
                std::string title = app_state_title_for_id(s_slotId[idx]);
                ui_detail_open(s_slotId[idx], title);
            }
        }, LV_EVENT_CLICKED, nullptr);

        lv_obj_add_event_cb(cont, [](lv_event_t *e) {
            lv_obj_t *obj = (lv_obj_t *)lv_event_get_target(e);
            int idx = -1;
            for (int k = 0; k < PAGE_SIZE; k++) {
                if (lv_obj_get_child(s_grid, k) == obj) { idx = k; break; }
            }
            if (idx >= 0 && !s_slotId[idx].empty()) {
                ui_play_card_now(s_slotId[idx]);
                ui_grid_set_status("Playing");
            }
        }, LV_EVENT_LONG_PRESSED, nullptr);
    }

    s_emptyBox = lv_obj_create(s_grid);
    lv_obj_set_size(s_emptyBox, 460, 180);
    lv_obj_center(s_emptyBox);
    lv_obj_set_style_bg_color(s_emptyBox, lv_color_hex(theme::kBgBar), 0);
    lv_obj_set_style_bg_opa(s_emptyBox, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(s_emptyBox, lv_color_hex(theme::kBorderMuted), 0);
    lv_obj_set_style_border_width(s_emptyBox, 1, 0);
    lv_obj_set_style_radius(s_emptyBox, 18, 0);
    lv_obj_set_scrollable(s_emptyBox, false);
    lv_obj_set_gesture_bubble(s_emptyBox, true);
    lv_obj_set_hidden(s_emptyBox, true);

    s_emptyLbl = lv_label_create(s_emptyBox);
    lv_label_set_text(s_emptyLbl, "No matching cards");
    lv_obj_set_width(s_emptyLbl, 420);
    lv_obj_set_style_text_align(s_emptyLbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(s_emptyLbl, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(s_emptyLbl, lv_color_hex(theme::kTextPrimary), 0);
    lv_obj_align(s_emptyLbl, LV_ALIGN_TOP_MID, 0, 22);

    s_showAllBtn = lv_button_create(s_emptyBox);
    lv_obj_set_size(s_showAllBtn, 200, 52);
    lv_obj_set_style_bg_color(s_showAllBtn, lv_color_hex(p.accentPrimary), 0);
    lv_obj_set_style_radius(s_showAllBtn, 26, 0);
    lv_obj_set_style_shadow_width(s_showAllBtn, 0, 0);
    lv_obj_align(s_showAllBtn, LV_ALIGN_BOTTOM_MID, 0, -18);
    lv_obj_add_event_cb(s_showAllBtn, onAllFilterClick, LV_EVENT_CLICKED, nullptr);
    lv_obj_t *sal = lv_label_create(s_showAllBtn);
    lv_label_set_text(sal, "Show All Cards");
    lv_obj_set_style_text_font(sal, &lv_font_montserrat_18, 0);
    lv_obj_set_style_text_color(sal, lv_color_white(), 0);
    lv_obj_center(sal);

    // A-Z Scrubber Rail (44 x 460 at right edge of Library view)
    s_rail = lv_obj_create(s_libraryView);
    lv_obj_set_size(s_rail, kAzRailW, kGridH);
    lv_obj_set_pos(s_rail, kContentW - kAzRailW, kLibHdrH);
    lv_obj_set_style_bg_opa(s_rail, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_rail, 0, 0);
    lv_obj_set_style_radius(s_rail, 0, 0);
    lv_obj_set_style_pad_all(s_rail, 0, 0);
    lv_obj_set_scrollable(s_rail, false);
    lv_obj_set_clickable(s_rail, true);
    lv_obj_add_event_cb(s_rail, onRailTouch, LV_EVENT_PRESSED, nullptr);
    lv_obj_add_event_cb(s_rail, onRailTouch, LV_EVENT_PRESSING, nullptr);
    lv_obj_add_event_cb(s_rail, onRailTouch, LV_EVENT_RELEASED, nullptr);
    lv_obj_add_event_cb(s_rail, onRailTouch, LV_EVENT_PRESS_LOST, nullptr);

    for (int i = 0; i < 26; i++) {
        lv_obj_t *ll = lv_label_create(s_rail);
        char s[2] = { (char)('A' + i), 0 };
        lv_label_set_text(ll, s);
        lv_obj_set_style_text_color(ll, lv_color_hex(theme::kTextMuted), 0);
        lv_obj_set_style_text_font(ll, &lv_font_montserrat_12, 0);
        lv_obj_set_size(ll, kAzRailW, 17);
        lv_obj_set_pos(ll, 0, 2 + (i * (kGridH - 6)) / 26);
        lv_obj_set_style_text_align(ll, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_clickable(ll, false);
        s_railLetters[i] = ll;
    }

    s_railBubble = lv_obj_create(scr);
    lv_obj_set_size(s_railBubble, 72, 72);
    lv_obj_set_style_bg_color(s_railBubble, lv_color_hex(theme::kAccentBlue), 0);
    lv_obj_set_style_bg_opa(s_railBubble, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_railBubble, 36, 0);
    lv_obj_set_style_border_width(s_railBubble, 2, 0);
    lv_obj_set_style_border_color(s_railBubble, lv_color_hex(0x93C5FD), 0);
    lv_obj_set_scrollable(s_railBubble, false);
    lv_obj_set_clickable(s_railBubble, false);
    lv_obj_set_hidden(s_railBubble, true);
    s_railBubbleLbl = lv_label_create(s_railBubble);
    lv_label_set_text(s_railBubbleLbl, "A");
    lv_obj_set_style_text_font(s_railBubbleLbl, &lv_font_montserrat_32, 0);
    lv_obj_set_style_text_color(s_railBubbleLbl, lv_color_white(), 0);
    lv_obj_center(s_railBubbleLbl);

    // ---- 4. Inline Series & Authors Split View (928 x 524) ----
    s_browseView = lv_obj_create(scr);
    lv_obj_set_size(s_browseView, kContentW, kContentH);
    lv_obj_set_pos(s_browseView, kContentX, 0);
    lv_obj_set_style_bg_opa(s_browseView, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_browseView, 0, 0);
    lv_obj_set_style_pad_all(s_browseView, 0, 0);
    lv_obj_set_scrollable(s_browseView, false);
    lv_obj_set_hidden(s_browseView, true);

    s_browseLeftList = lv_obj_create(s_browseView);
    lv_obj_set_size(s_browseLeftList, 296, kContentH);
    lv_obj_set_pos(s_browseLeftList, 0, 0);
    lv_obj_set_style_bg_color(s_browseLeftList, lv_color_hex(theme::kBgBar), 0);
    lv_obj_set_style_bg_opa(s_browseLeftList, LV_OPA_60, 0);
    lv_obj_set_style_border_width(s_browseLeftList, 1, 0);
    lv_obj_set_style_border_side(s_browseLeftList, LV_BORDER_SIDE_RIGHT, 0);
    lv_obj_set_style_border_color(s_browseLeftList, lv_color_hex(theme::kBorderMuted), 0);
    lv_obj_set_style_radius(s_browseLeftList, 0, 0);
    lv_obj_set_style_pad_all(s_browseLeftList, 12, 0);
    lv_obj_set_style_pad_row(s_browseLeftList, 8, 0);
    lv_obj_set_flex_flow(s_browseLeftList, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_gesture_bubble(s_browseLeftList, true);

    lv_obj_t *rightPane = lv_obj_create(s_browseView);
    lv_obj_set_size(rightPane, kContentW - 296, kContentH);
    lv_obj_set_pos(rightPane, 296, 0);
    lv_obj_set_style_bg_opa(rightPane, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(rightPane, 0, 0);
    lv_obj_set_style_pad_all(rightPane, 0, 0);
    lv_obj_set_scrollable(rightPane, false);

    lv_obj_t *subHdr = lv_obj_create(rightPane);
    lv_obj_set_size(subHdr, kContentW - 296, 56);
    lv_obj_set_pos(subHdr, 0, 0);
    lv_obj_set_style_bg_opa(subHdr, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(subHdr, 0, 0);
    lv_obj_set_style_pad_hor(subHdr, 18, 0);
    lv_obj_set_scrollable(subHdr, false);

    s_browseRightTitle = lv_label_create(subHdr);
    lv_label_set_text(s_browseRightTitle, "");
    lv_label_set_long_mode(s_browseRightTitle, LV_LABEL_LONG_DOT);
    lv_obj_set_width(s_browseRightTitle, 344);
    lv_obj_set_height(s_browseRightTitle, lv_font_get_line_height(&lv_font_montserrat_20));
    lv_obj_set_style_text_font(s_browseRightTitle, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(s_browseRightTitle, lv_color_hex(theme::kTextPrimary), 0);
    lv_obj_align(s_browseRightTitle, LV_ALIGN_LEFT_MID, 0, 0);

    s_browseRightFilterBtn = lv_button_create(subHdr);
    lv_obj_set_size(s_browseRightFilterBtn, 126, 38);
    lv_obj_set_style_bg_color(s_browseRightFilterBtn, lv_color_hex(theme::kAccentBlue), 0);
    lv_obj_set_style_radius(s_browseRightFilterBtn, 19, 0);
    lv_obj_set_style_shadow_width(s_browseRightFilterBtn, 0, 0);
    lv_obj_align(s_browseRightFilterBtn, LV_ALIGN_RIGHT_MID, -124, 0);
    lv_obj_t *fbl = lv_label_create(s_browseRightFilterBtn);
    lv_label_set_text(fbl, "Filter Grid");
    lv_obj_set_style_text_font(fbl, &lv_font_montserrat_14, 0);
    lv_obj_center(fbl);
    lv_obj_add_event_cb(s_browseRightFilterBtn, [](lv_event_t *) {
        bool authorsMode = (s_activeTab == kTabAuthors);
        if (!authorsMode) {
            if (s_browseSelectedIdx >= 0 && s_browseSelectedIdx < (int)s_browseSeries.size()) {
                g_app.currentSeries = s_browseSeries[s_browseSelectedIdx].name;
                g_app.currentAuthor.clear();
                g_app.currentSource.clear();
            }
        } else {
            if (s_browseSelectedIdx >= 0 && s_browseSelectedIdx < (int)s_browseAuthors.size()) {
                g_app.currentAuthor = s_browseAuthors[s_browseSelectedIdx].name;
                g_app.currentSeries.clear();
                g_app.currentSource.clear();
            }
        }
        ui_grid_show_tab(kTabLibrary);
        ui_grid_apply_view(0);
    }, LV_EVENT_CLICKED, nullptr);

    s_browseRightGrid = lv_obj_create(rightPane);
    lv_obj_set_size(s_browseRightGrid, kContentW - 296, kContentH - 56);
    lv_obj_set_pos(s_browseRightGrid, 0, 56);
    lv_obj_set_style_bg_opa(s_browseRightGrid, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_browseRightGrid, 0, 0);
    lv_obj_set_style_pad_all(s_browseRightGrid, 16, 0);
    lv_obj_set_style_pad_column(s_browseRightGrid, 14, 0);
    lv_obj_set_style_pad_row(s_browseRightGrid, 14, 0);
    lv_obj_set_flex_flow(s_browseRightGrid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_gesture_bubble(s_browseRightGrid, true);

    // ---- 5. Bottom Floating Dock (928 x 76) ----
    s_botDock = lv_obj_create(scr);
    lv_obj_set_size(s_botDock, kContentW, kBotDockH);
    lv_obj_set_pos(s_botDock, kContentX, kContentH);
    lv_obj_set_style_bg_color(s_botDock, lv_color_hex(p.bgCanvas), 0);
    lv_obj_set_style_bg_opa(s_botDock, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_botDock, 0, 0);
    lv_obj_set_style_radius(s_botDock, 0, 0);
    lv_obj_set_style_pad_all(s_botDock, 0, 0);
    lv_obj_set_scrollable(s_botDock, false);

    s_libBotControls = lv_obj_create(s_botDock);
    lv_obj_set_size(s_libBotControls, 356, kBotDockH);
    lv_obj_set_pos(s_libBotControls, 0, 0);
    lv_obj_set_style_bg_opa(s_libBotControls, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_libBotControls, 0, 0);
    lv_obj_set_style_pad_all(s_libBotControls, 0, 0);
    lv_obj_set_scrollable(s_libBotControls, false);
    lv_obj_set_hidden(s_libBotControls, true);

    s_sortBtn = lv_button_create(s_libBotControls);
    lv_obj_set_size(s_sortBtn, 112, 44);
    lv_obj_set_pos(s_sortBtn, 14, 16);
    lv_obj_set_style_bg_color(s_sortBtn, lv_color_hex(p.bgElevated), 0);
    lv_obj_set_style_radius(s_sortBtn, 22, 0);
    lv_obj_set_style_border_width(s_sortBtn, 1, 0);
    lv_obj_set_style_border_color(s_sortBtn, lv_color_hex(p.borderMuted), 0);
    lv_obj_set_style_shadow_width(s_sortBtn, 0, 0);
    lv_obj_add_event_cb(s_sortBtn, onSortCycle, LV_EVENT_CLICKED, nullptr);
    s_sortLbl = lv_label_create(s_sortBtn);
    lv_label_set_text(s_sortLbl, "Sort: A-Z");
    lv_obj_set_style_text_font(s_sortLbl, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_sortLbl, lv_color_hex(p.textPrimary), 0);
    lv_obj_center(s_sortLbl);

    auto mkStepBtn = [&](const char *txt, int x, lv_event_cb_t cb, lv_obj_t **outLbl) {
        lv_obj_t *b = lv_button_create(s_libBotControls);
        lv_obj_set_size(b, 40, 44);
        lv_obj_set_pos(b, x, 16);
        lv_obj_set_style_bg_color(b, lv_color_hex(p.bgElevated), 0);
        lv_obj_set_style_radius(b, 22, 0);
        lv_obj_set_style_border_width(b, 0, 0);
        lv_obj_set_style_shadow_width(b, 0, 0);
        lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, nullptr);
        lv_obj_t *l = lv_label_create(b);
        lv_label_set_text(l, txt);
        lv_obj_set_style_text_font(l, &lv_font_montserrat_16, 0);
        lv_obj_set_style_text_color(l, lv_color_hex(p.textPrimary), 0);
        lv_obj_center(l);
        if (outLbl) *outLbl = l;
        return b;
    };
    s_prevBtn = mkStepBtn(LV_SYMBOL_LEFT, 130, onPrevClick, &s_prevLbl);

    s_pageDotsRow = lv_obj_create(s_libBotControls);
    lv_obj_set_size(s_pageDotsRow, 122, 44);
    lv_obj_set_pos(s_pageDotsRow, 172, 16);
    lv_obj_set_style_bg_opa(s_pageDotsRow, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_pageDotsRow, 0, 0);
    lv_obj_set_style_pad_all(s_pageDotsRow, 0, 0);
    lv_obj_set_style_pad_column(s_pageDotsRow, 8, 0);
    lv_obj_set_flex_flow(s_pageDotsRow, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_pageDotsRow, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scrollable(s_pageDotsRow, false);

    s_nextBtn = mkStepBtn(LV_SYMBOL_RIGHT, 296, onNextClick, &s_nextLbl);

    // Floating Mini-Player Pill
    s_npPill = lv_obj_create(s_botDock);
    lv_obj_set_size(s_npPill, 548, 58);
    lv_obj_align(s_npPill, LV_ALIGN_RIGHT_MID, -18, 0);
    lv_obj_set_style_bg_color(s_npPill, lv_color_hex(p.bgBar), 0);
    lv_obj_set_style_bg_opa(s_npPill, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_npPill, 1, 0);
    lv_obj_set_style_border_color(s_npPill, lv_color_hex(p.borderMuted), 0);
    lv_obj_set_style_radius(s_npPill, 29, 0);
    lv_obj_set_style_pad_all(s_npPill, 7, 0);
    lv_obj_set_scrollable(s_npPill, false);
    lv_obj_set_clickable(s_npPill, true);
    lv_obj_add_event_cb(s_npPill, [](lv_event_t *) { ui_modals_open_player(); }, LV_EVENT_CLICKED, nullptr);

    s_npIdleBadge = lv_obj_create(s_npPill);
    lv_obj_set_size(s_npIdleBadge, 44, 44);
    lv_obj_set_style_bg_color(s_npIdleBadge, lv_color_hex(p.bgElevated), 0);
    lv_obj_set_style_bg_opa(s_npIdleBadge, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_npIdleBadge, 0, 0);
    lv_obj_set_style_radius(s_npIdleBadge, 22, 0);
    lv_obj_set_style_pad_all(s_npIdleBadge, 0, 0);
    lv_obj_set_scrollable(s_npIdleBadge, false);
    lv_obj_set_clickable(s_npIdleBadge, false);
    lv_obj_align(s_npIdleBadge, LV_ALIGN_LEFT_MID, 0, 0);
    s_npIdleIcon = lv_label_create(s_npIdleBadge);
    lv_label_set_text(s_npIdleIcon, LV_SYMBOL_AUDIO);
    lv_obj_set_style_text_font(s_npIdleIcon, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(s_npIdleIcon, lv_color_hex(p.textMuted), 0);
    lv_obj_center(s_npIdleIcon);
    lv_obj_set_clickable(s_npIdleIcon, false);

    s_npImg = lv_image_create(s_npPill);
    lv_obj_set_size(s_npImg, 44, 44);
    lv_image_set_scale(s_npImg, 44 * 256 / THUMB_SIZE);
    lv_obj_set_style_bg_color(s_npImg, lv_color_hex(p.bgCard), 0);
    lv_obj_set_style_bg_opa(s_npImg, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_npImg, 22, 0);
    lv_obj_set_style_clip_corner(s_npImg, true, 0);
    lv_obj_align(s_npImg, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_set_hidden(s_npImg, true);

    s_npDot = lv_obj_create(s_npPill);
    lv_obj_set_size(s_npDot, 10, 10);
    lv_obj_set_style_radius(s_npDot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(s_npDot, lv_color_hex(p.textDim), 0);
    lv_obj_set_style_bg_opa(s_npDot, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_npDot, 0, 0);
    lv_obj_align(s_npDot, LV_ALIGN_TOP_LEFT, 56, 7);

    s_npTitleLbl = lv_label_create(s_npPill);
    lv_label_set_text(s_npTitleLbl, "Yoto Player");
    lv_label_set_long_mode(s_npTitleLbl, LV_LABEL_LONG_DOT);
    lv_obj_set_width(s_npTitleLbl, 396);
    lv_obj_set_style_text_font(s_npTitleLbl, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(s_npTitleLbl, lv_color_hex(p.textPrimary), 0);
    lv_obj_align(s_npTitleLbl, LV_ALIGN_TOP_LEFT, 72, 2);

    s_npPlayerLbl = lv_label_create(s_npPill);
    lv_label_set_text(s_npPlayerLbl, "Ready");
    lv_label_set_long_mode(s_npPlayerLbl, LV_LABEL_LONG_DOT);
    lv_obj_set_width(s_npPlayerLbl, 408);
    lv_obj_set_style_text_font(s_npPlayerLbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(s_npPlayerLbl, lv_color_hex(p.textMuted), 0);
    lv_obj_align(s_npPlayerLbl, LV_ALIGN_BOTTOM_LEFT, 56, -2);

    s_npPlayPauseBtn = lv_button_create(s_npPill);
    lv_obj_set_size(s_npPlayPauseBtn, 44, 44);
    lv_obj_set_style_radius(s_npPlayPauseBtn, 22, 0);
    lv_obj_set_style_bg_color(s_npPlayPauseBtn, lv_color_hex(theme::kBgElevated), 0);
    lv_obj_set_style_shadow_width(s_npPlayPauseBtn, 0, 0);
    lv_obj_align(s_npPlayPauseBtn, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_set_hidden(s_npPlayPauseBtn, true);
    lv_obj_add_event_cb(s_npPlayPauseBtn, onQuickPlayPause, LV_EVENT_CLICKED, nullptr);
    s_npPlayPauseLbl = lv_label_create(s_npPlayPauseBtn);
    lv_label_set_text(s_npPlayPauseLbl, LV_SYMBOL_PAUSE);
    lv_obj_set_style_text_font(s_npPlayPauseLbl, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(s_npPlayPauseLbl, lv_color_hex(theme::kTextPrimary), 0);
    lv_obj_center(s_npPlayPauseLbl);

    // ---- 6. Top-Right Status Label & 5-Tap Developer Zone (always reachable) ----
    s_statusLbl = lv_label_create(scr);
    lv_label_set_text(s_statusLbl, "Starting...");
    lv_label_set_long_mode(s_statusLbl, LV_LABEL_LONG_DOT);
    lv_obj_set_width(s_statusLbl, 130);
    lv_obj_set_style_text_font(s_statusLbl, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_statusLbl, lv_color_hex(theme::kTextMuted), 0);
    lv_obj_set_style_text_align(s_statusLbl, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_align(s_statusLbl, LV_ALIGN_TOP_RIGHT, -16, 18);

    lv_obj_t *devZone = lv_obj_create(scr);
    lv_obj_set_size(devZone, 100, 56);
    lv_obj_align(devZone, LV_ALIGN_TOP_RIGHT, 0, 0);
    lv_obj_set_style_bg_opa(devZone, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(devZone, 0, 0);
    lv_obj_set_style_pad_all(devZone, 0, 0);
    lv_obj_set_scrollable(devZone, false);
    lv_obj_set_clickable(devZone, true);
    lv_obj_add_event_cb(devZone, onDevTapZone, LV_EVENT_CLICKED, nullptr);

    ui_grid_apply_theme();
    ui_grid_show_tab(kTabHome);
    ESP_LOGI(TAG, "9-inch Material 3 rail + Editorial Home initialized");
}
