// ui_grid.cpp — 1024x600 5x2 library grid, top filter bar, bottom player bar,
// and right-hand A-Z quick-jump rail.
#include "ui_internal.h"
#include "ui_theme.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <string>

#include "esp_log.h"
#include "lvgl.h"

#include "app/app_state.h"
#include "app/config.h"
#include "board/board.h"
#include "net/net_task.h"

static const char *TAG = "ui_grid";

static const int kTopBarH = 68;
static const int kBotBarH = 76;
static const int kRailW   = 44;
static const int kGridW   = BOARD_LCD_H_RES - kRailW;               // 980
static const int kGridH   = BOARD_LCD_V_RES - kTopBarH - kBotBarH;    // 456

static lv_obj_t *s_grid = nullptr;
static lv_obj_t *s_slotImg[PAGE_SIZE] = {};
static std::string s_slotId[PAGE_SIZE];

static lv_obj_t *s_homeBtn = nullptr;
static lv_obj_t *s_recentBtn = nullptr;
static lv_obj_t *s_newBtn = nullptr;
static lv_obj_t *s_creativeBtn = nullptr;
static lv_obj_t *s_purchasedBtn = nullptr;
static lv_obj_t *s_podcastsBtn = nullptr;
static lv_obj_t *s_browseBtn = nullptr;
static lv_obj_t *s_browseLbl = nullptr;
static lv_obj_t *s_statusLbl = nullptr;

static lv_obj_t *s_prevBtn = nullptr;
static lv_obj_t *s_nextBtn = nullptr;
static lv_obj_t *s_pageLbl = nullptr;

static lv_obj_t *s_npPill = nullptr;
static lv_obj_t *s_npImg = nullptr;
static lv_obj_t *s_npDot = nullptr;
static lv_obj_t *s_npTitleLbl = nullptr;
static lv_obj_t *s_npPlayerLbl = nullptr;
static lv_obj_t *s_npPlayPauseBtn = nullptr;
static lv_obj_t *s_npPlayPauseLbl = nullptr;

static bool s_loading = false;
static int  s_pendingPage = -1;
static int  s_lastNavDir = 1;
static uint64_t s_devTapTimes[5] = {};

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
    if (b) lv_obj_set_style_bg_color(b, lv_color_hex(theme::kBgElevated), 0);
    lv_timer_delete(t);
}

static void flashBtn(lv_obj_t *b) {
    if (!b) return;
    lv_obj_set_style_bg_color(b, lv_color_hex(theme::kAccentBlue), 0);
    lv_timer_t *t = lv_timer_create(resetBtnColorCb, 160, b);
    lv_timer_set_repeat_count(t, 1);
}

void ui_grid_detach_cover_dsc(const lv_image_dsc_t *dsc) {
    if (!dsc) return;
    for (int i = 0; i < PAGE_SIZE; i++) {
        if (s_slotImg[i] && lv_image_get_src(s_slotImg[i]) == dsc) {
            lv_image_set_src(s_slotImg[i], nullptr);
        }
    }
    if (s_npImg && lv_image_get_src(s_npImg) == dsc) {
        lv_image_set_src(s_npImg, nullptr);
    }
    lv_image_cache_drop(dsc);
}

void ui_grid_render() {
    if (!s_grid) return;

    int keepStart = std::max(0, (g_app.currentPage - 1) * PAGE_SIZE);
    int keepEnd   = std::min((int)g_app.visibleCardIdx.size(), (g_app.currentPage + 2) * PAGE_SIZE);
    cover_cache_evict(keepStart, keepEnd, ui_grid_detach_cover_dsc);

    int start = g_app.currentPage * PAGE_SIZE;
    int end   = std::min((int)g_app.visibleCardIdx.size(), start + PAGE_SIZE);

    for (int i = 0; i < PAGE_SIZE; i++) {
        lv_obj_t *cont = lv_obj_get_child(s_grid, i);
        if (!cont) continue;

        if (i < end - start) {
            const CardMeta *cm = app_state_visible_card(start + i);
            if (!cm) continue;
            s_slotId[i] = cm->id;

            lv_obj_t *img   = lv_obj_get_child(cont, 0);
            lv_obj_t *lbl   = lv_obj_get_child(cont, 1);
            lv_obj_t *badge = lv_obj_get_child(cont, 2);

            lv_label_set_text(lbl, cm->title.c_str());
            if (badge) {
                if (cm->sequenceNumber > 0) {
                    lv_label_set_text_fmt(badge, "#%d", cm->sequenceNumber);
                    lv_obj_set_hidden(badge, false);
                } else {
                    lv_obj_set_hidden(badge, true);
                }
            }

            const lv_image_dsc_t *dsc = cover_cache_get_dsc(cm->id);
            if (dsc) {
                lv_image_set_src(img, dsc);
                lv_obj_invalidate(img);
            } else {
                lv_image_set_src(img, nullptr);
                applyPlaceholderTile(img, cm->id.c_str());
            }
            s_slotImg[i] = img;

            char *oldTitle = (char *)lv_obj_get_user_data(cont);
            if (oldTitle) free(oldTitle);
            lv_obj_set_user_data(cont, strdup(cm->title.c_str()));

            lv_obj_set_hidden(cont, false);
        } else {
            lv_obj_set_hidden(cont, true);
            s_slotImg[i] = nullptr;
            s_slotId[i].clear();
        }
    }

    if (s_pageLbl) {
        lv_label_set_text_fmt(s_pageLbl, "Page %d / %d  (%u)",
                              g_app.currentPage + 1, app_state_max_page(),
                              (unsigned)g_app.visibleCardIdx.size());
    }
}

void ui_grid_load_page(int page, int navDir) {
    s_loading = true;
    s_lastNavDir = navDir;
    g_app.currentPage = std::max(0, std::min(page, app_state_max_page() - 1));
    s_pendingPage = -1;
    app_state_save_ui();

    ui_grid_render();
    animateGridIn(navDir);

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
    if (s_loading) {
        s_pendingPage = target;
        s_lastNavDir = navDir;
        g_app.currentPage = target;
        ui_grid_render();
        animateGridIn(navDir);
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
    ui_grid_update_now_playing();
}

void ui_grid_update_filter_buttons() {
    auto styleBtn = [](lv_obj_t *b, bool active, uint32_t activeCol) {
        if (!b) return;
        lv_obj_set_style_bg_color(b, lv_color_hex(active ? activeCol : theme::kBgElevated), 0);
    };

    bool isAll = g_app.currentSource.empty() && g_app.currentAuthor.empty() && g_app.currentSeries.empty();
    styleBtn(s_homeBtn, isAll, theme::kAccentBlue);
    styleBtn(s_recentBtn, g_app.currentSource == "recent", theme::kAccentPurple);
    styleBtn(s_newBtn, g_app.currentSource == "new", theme::kAccentAmber);
    styleBtn(s_creativeBtn, g_app.currentSource == "creative", theme::kAccentGreen);
    styleBtn(s_purchasedBtn, g_app.currentSource == "purchased", theme::kAccentBlue);
    styleBtn(s_podcastsBtn, g_app.currentSource == "podcasts", theme::kAccentAmber);

    bool browsingFilter = !g_app.currentSeries.empty() || !g_app.currentAuthor.empty();
    styleBtn(s_browseBtn, browsingFilter, theme::kAccentPurple);
    if (s_browseLbl) {
        if (!g_app.currentSeries.empty()) {
            lv_label_set_text(s_browseLbl, (std::string(LV_SYMBOL_LIST " ") + g_app.currentSeries).c_str());
        } else if (!g_app.currentAuthor.empty()) {
            lv_label_set_text(s_browseLbl, (std::string(LV_SYMBOL_EDIT " ") + g_app.currentAuthor).c_str());
        } else {
            lv_label_set_text(s_browseLbl, LV_SYMBOL_LIST " Browse");
        }
    }
}

void ui_grid_update_now_playing() {
    if (s_npTitleLbl) {
        if (!g_app.nowPlayingTitle.empty()) {
            lv_label_set_text(s_npTitleLbl, g_app.nowPlayingTitle.c_str());
        } else if (!g_app.nowPlayingId.empty()) {
            std::string t = app_state_title_for_id(g_app.nowPlayingId);
            lv_label_set_text(s_npTitleLbl, t.empty() ? "Playing" : t.c_str());
        } else {
            lv_label_set_text(s_npTitleLbl, "Tap to control player");
        }
    }

    if (s_npPlayerLbl) {
        std::string dev = yotoGetDeviceName();
        if (dev.empty()) dev = "Yoto Player";
        lv_label_set_text(s_npPlayerLbl, dev.c_str());
    }

    if (s_npDot) {
        uint32_t col = theme::kTextDim;
        if (board_wifi_connected()) {
            col = g_app.deviceOnline ? theme::kAccentGreen : theme::kAccentAmber;
        }
        lv_obj_set_style_bg_color(s_npDot, lv_color_hex(col), 0);
    }

    if (s_npPlayPauseBtn && s_npPlayPauseLbl) {
        if (!g_app.nowPlayingId.empty()) {
            lv_obj_set_hidden(s_npPlayPauseBtn, false);
            lv_label_set_text(s_npPlayPauseLbl, g_app.isPlaying ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY);
            lv_obj_set_style_bg_color(
                s_npPlayPauseBtn,
                lv_color_hex(g_app.isPlaying ? theme::kBgElevated : theme::kAccentGreen), 0);
        } else {
            lv_obj_set_hidden(s_npPlayPauseBtn, true);
        }
    }

    if (s_npImg) {
        const lv_image_dsc_t *dsc = !g_app.nowPlayingId.empty()
                                        ? cover_cache_get_dsc(g_app.nowPlayingId)
                                        : nullptr;
        lv_image_set_src(s_npImg, dsc);
    }
}

void ui_grid_set_status(const char *text) {
    if (s_statusLbl) lv_label_set_text(s_statusLbl, text ? text : "");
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
    if (s_pendingPage >= 0) {
        int next = s_pendingPage;
        s_pendingPage = -1;
        ui_grid_load_page(next, s_lastNavDir);
    }
}

bool ui_grid_is_loading()         { return s_loading; }
bool ui_grid_has_pending_page()   { return s_pendingPage >= 0; }

// ---------- Event handlers ----------

static void toggleSource(const char *src) {
    std::string next = (src && src[0]) ? src : "";
    g_app.currentSource = (g_app.currentSource == next) ? "" : next;
    g_app.currentAuthor.clear();
    g_app.currentSeries.clear();
    ui_grid_apply_view(0);
}

static void onHomeClick(lv_event_t *) {
    if (!g_app.currentSource.empty() || !g_app.currentAuthor.empty() || !g_app.currentSeries.empty()) {
        g_app.currentSource.clear();
        g_app.currentAuthor.clear();
        g_app.currentSeries.clear();
        ui_grid_apply_view(0);
    }
}

static void onPrevClick(lv_event_t *) {
    flashBtn(s_prevBtn);
    int total = app_state_max_page();
    if (total <= 1) return;
    int cur = (s_pendingPage >= 0) ? s_pendingPage : g_app.currentPage;
    int next = (cur > 0) ? (cur - 1) : (total - 1);
    ui_grid_go_to_page(next, -1);
}

static void onNextClick(lv_event_t *) {
    flashBtn(s_nextBtn);
    int total = app_state_max_page();
    if (total <= 1) return;
    int cur = (s_pendingPage >= 0) ? s_pendingPage : g_app.currentPage;
    int next = (cur + 1) % total;
    ui_grid_go_to_page(next, 1);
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
    if (g_app.visibleCardIdx.empty()) return;
    int target = -1;
    for (int i = 0; i < (int)g_app.visibleCardIdx.size(); i++) {
        const CardMeta *c = app_state_visible_card(i);
        char ch = (c && !c->title.empty()) ? (char)std::toupper((unsigned char)c->title[0]) : '#';
        if (ch >= want) { target = i; break; }
    }
    if (target < 0) target = (int)g_app.visibleCardIdx.size() - 1;
    int page = target / PAGE_SIZE;
    int dir = (page >= g_app.currentPage) ? 1 : -1;
    ui_grid_go_to_page(page, dir);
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
    if (g_app.isPlaying) {
        net_pause();
        g_app.isPlaying = false;
    } else {
        net_resume();
        g_app.isPlaying = true;
    }
    ui_grid_update_now_playing();
}

static lv_obj_t *makeTopBtn(lv_obj_t *parent, int x, int w, const char *text,
                            lv_event_cb_t cb, void *userData = nullptr,
                            lv_obj_t **outLbl = nullptr) {
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_size(b, w, 46);
    lv_obj_set_style_bg_color(b, lv_color_hex(theme::kBgElevated), 0);
    lv_obj_set_style_radius(b, 12, 0);
    lv_obj_set_style_border_width(b, 0, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_align(b, LV_ALIGN_LEFT_MID, x, 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, userData);

    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_set_width(l, w - 12);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(l, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(theme::kTextPrimary), 0);
    lv_obj_center(l);
    if (outLbl) *outLbl = l;
    return b;
}

void ui_grid_create(lv_obj_t *scr) {
    lv_obj_set_style_bg_color(scr, lv_color_hex(theme::kBgCanvas), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_set_scrollable(scr, false);
    lv_obj_set_style_pad_all(scr, 0, 0);

    // ---- Top bar ----
    lv_obj_t *top = lv_obj_create(scr);
    lv_obj_set_size(top, BOARD_LCD_H_RES, kTopBarH);
    lv_obj_align(top, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_set_style_bg_color(top, lv_color_hex(theme::kBgBar), 0);
    lv_obj_set_style_bg_opa(top, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(top, 0, 0);
    lv_obj_set_style_radius(top, 0, 0);
    lv_obj_set_style_pad_all(top, 0, 0);
    lv_obj_set_scrollable(top, false);

    s_homeBtn      = makeTopBtn(top, 12,  92,  LV_SYMBOL_HOME " Home", onHomeClick);
    s_recentBtn    = makeTopBtn(top, 112, 100, LV_SYMBOL_PLAY " Recent", [](lv_event_t *) { toggleSource("recent"); });
    s_newBtn       = makeTopBtn(top, 220, 82,  LV_SYMBOL_PLUS " New", [](lv_event_t *) { toggleSource("new"); });
    s_creativeBtn  = makeTopBtn(top, 310, 106, LV_SYMBOL_EDIT " Creative", [](lv_event_t *) { toggleSource("creative"); });
    s_purchasedBtn = makeTopBtn(top, 424, 122, LV_SYMBOL_AUDIO " Purchased", [](lv_event_t *) { toggleSource("purchased"); });
    s_podcastsBtn  = makeTopBtn(top, 554, 112, LV_SYMBOL_AUDIO " Podcasts", [](lv_event_t *) { toggleSource("podcasts"); });
    s_browseBtn    = makeTopBtn(top, 674, 118, LV_SYMBOL_LIST " Browse",
                                [](lv_event_t *) { ui_modals_open_browse(false); }, nullptr, &s_browseLbl);

    s_statusLbl = lv_label_create(top);
    lv_label_set_text(s_statusLbl, "Starting...");
    lv_label_set_long_mode(s_statusLbl, LV_LABEL_LONG_DOT);
    lv_obj_set_width(s_statusLbl, 206);
    lv_obj_set_style_text_font(s_statusLbl, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_statusLbl, lv_color_hex(theme::kTextMuted), 0);
    lv_obj_set_style_text_align(s_statusLbl, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_align(s_statusLbl, LV_ALIGN_RIGHT_MID, -16, 0);

    // Hidden 5-tap developer zone over the status label
    lv_obj_t *devZone = lv_obj_create(top);
    lv_obj_set_size(devZone, 210, 62);
    lv_obj_align(devZone, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_set_style_bg_opa(devZone, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(devZone, 0, 0);
    lv_obj_set_style_pad_all(devZone, 0, 0);
    lv_obj_set_scrollable(devZone, false);
    lv_obj_set_clickable(devZone, true);
    lv_obj_add_event_cb(devZone, onDevTapZone, LV_EVENT_CLICKED, nullptr);

    // ---- Bottom bar ----
    lv_obj_t *bot = lv_obj_create(scr);
    lv_obj_set_size(bot, BOARD_LCD_H_RES, kBotBarH);
    lv_obj_align(bot, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_bg_color(bot, lv_color_hex(theme::kBgBar), 0);
    lv_obj_set_style_bg_opa(bot, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(bot, 0, 0);
    lv_obj_set_style_radius(bot, 0, 0);
    lv_obj_set_style_pad_all(bot, 0, 0);
    lv_obj_set_scrollable(bot, false);

    auto mkNavBtn = [&](const char *txt, int x, lv_event_cb_t cb) {
        lv_obj_t *b = lv_button_create(bot);
        lv_obj_set_size(b, 128, 52);
        lv_obj_set_style_bg_color(b, lv_color_hex(theme::kBgElevated), 0);
        lv_obj_set_style_radius(b, 12, 0);
        lv_obj_set_style_border_width(b, 0, 0);
        lv_obj_set_style_shadow_width(b, 0, 0);
        lv_obj_align(b, LV_ALIGN_LEFT_MID, x, 0);
        lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, nullptr);
        lv_obj_t *l = lv_label_create(b);
        lv_label_set_text(l, txt);
        lv_obj_set_style_text_font(l, &lv_font_montserrat_18, 0);
        lv_obj_set_style_text_color(l, lv_color_hex(theme::kTextPrimary), 0);
        lv_obj_center(l);
        return b;
    };
    s_prevBtn = mkNavBtn(LV_SYMBOL_LEFT " Prev", 16, onPrevClick);
    s_nextBtn = mkNavBtn("Next " LV_SYMBOL_RIGHT, 154, onNextClick);

    s_pageLbl = lv_label_create(bot);
    lv_label_set_text(s_pageLbl, "Page 1 / 1");
    lv_obj_set_style_text_font(s_pageLbl, &lv_font_montserrat_18, 0);
    lv_obj_set_style_text_color(s_pageLbl, lv_color_hex(theme::kTextMuted), 0);
    lv_obj_align(s_pageLbl, LV_ALIGN_LEFT_MID, 304, 0);

    // Rich Now Playing pill on the right
    s_npPill = lv_obj_create(bot);
    lv_obj_set_size(s_npPill, 420, 56);
    lv_obj_align(s_npPill, LV_ALIGN_RIGHT_MID, -16, 0);
    lv_obj_set_style_bg_color(s_npPill, lv_color_hex(theme::kBgElevated), 0);
    lv_obj_set_style_bg_opa(s_npPill, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_npPill, 1, 0);
    lv_obj_set_style_border_color(s_npPill, lv_color_hex(theme::kBorderMuted), 0);
    lv_obj_set_style_radius(s_npPill, 14, 0);
    lv_obj_set_style_pad_all(s_npPill, 6, 0);
    lv_obj_set_scrollable(s_npPill, false);
    lv_obj_set_clickable(s_npPill, true);
    lv_obj_add_event_cb(s_npPill, [](lv_event_t *) { ui_modals_open_player(); }, LV_EVENT_CLICKED, nullptr);

    s_npImg = lv_image_create(s_npPill);
    lv_obj_set_size(s_npImg, 44, 44);
    lv_image_set_scale(s_npImg, 44 * 256 / THUMB_SIZE);
    lv_obj_set_style_bg_color(s_npImg, lv_color_hex(theme::kBgCard), 0);
    lv_obj_set_style_bg_opa(s_npImg, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_npImg, 8, 0);
    lv_obj_set_style_clip_corner(s_npImg, true, 0);
    lv_obj_align(s_npImg, LV_ALIGN_LEFT_MID, 0, 0);

    s_npDot = lv_obj_create(s_npPill);
    lv_obj_set_size(s_npDot, 10, 10);
    lv_obj_set_style_radius(s_npDot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(s_npDot, lv_color_hex(theme::kTextDim), 0);
    lv_obj_set_style_bg_opa(s_npDot, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_npDot, 0, 0);
    lv_obj_align(s_npDot, LV_ALIGN_TOP_LEFT, 54, 6);

    s_npTitleLbl = lv_label_create(s_npPill);
    lv_label_set_text(s_npTitleLbl, "Tap to control player");
    lv_label_set_long_mode(s_npTitleLbl, LV_LABEL_LONG_DOT);
    lv_obj_set_width(s_npTitleLbl, 276);
    lv_obj_set_style_text_font(s_npTitleLbl, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(s_npTitleLbl, lv_color_hex(theme::kTextPrimary), 0);
    lv_obj_align(s_npTitleLbl, LV_ALIGN_TOP_LEFT, 70, 2);

    s_npPlayerLbl = lv_label_create(s_npPill);
    lv_label_set_text(s_npPlayerLbl, "Yoto Player");
    lv_label_set_long_mode(s_npPlayerLbl, LV_LABEL_LONG_DOT);
    lv_obj_set_width(s_npPlayerLbl, 286);
    lv_obj_set_style_text_font(s_npPlayerLbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(s_npPlayerLbl, lv_color_hex(theme::kTextMuted), 0);
    lv_obj_align(s_npPlayerLbl, LV_ALIGN_BOTTOM_LEFT, 54, -2);

    s_npPlayPauseBtn = lv_button_create(s_npPill);
    lv_obj_set_size(s_npPlayPauseBtn, 44, 44);
    lv_obj_set_style_radius(s_npPlayPauseBtn, 10, 0);
    lv_obj_set_style_bg_color(s_npPlayPauseBtn, lv_color_hex(theme::kBgCard), 0);
    lv_obj_set_style_shadow_width(s_npPlayPauseBtn, 0, 0);
    lv_obj_align(s_npPlayPauseBtn, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_set_hidden(s_npPlayPauseBtn, true);
    lv_obj_add_event_cb(s_npPlayPauseBtn, onQuickPlayPause, LV_EVENT_CLICKED, nullptr);
    s_npPlayPauseLbl = lv_label_create(s_npPlayPauseBtn);
    lv_label_set_text(s_npPlayPauseLbl, LV_SYMBOL_PAUSE);
    lv_obj_set_style_text_font(s_npPlayPauseLbl, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(s_npPlayPauseLbl, lv_color_hex(theme::kTextPrimary), 0);
    lv_obj_center(s_npPlayPauseLbl);

    // ---- 5x2 Grid ----
    s_grid = lv_obj_create(scr);
    lv_obj_set_size(s_grid, kGridW, kGridH);
    lv_obj_align(s_grid, LV_ALIGN_TOP_LEFT, 0, kTopBarH);
    lv_obj_set_style_bg_opa(s_grid, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_grid, 0, 0);
    lv_obj_set_style_pad_all(s_grid, 0, 0);
    lv_obj_set_scrollable(s_grid, false);
    lv_obj_set_gesture_bubble(s_grid, false);
    lv_obj_add_event_cb(s_grid, onGridGesture, LV_EVENT_GESTURE, nullptr);

    const int cellW = kGridW / GRID_COLS;  // 196
    const int cellH = kGridH / GRID_ROWS;  // 228

    for (int i = 0; i < PAGE_SIZE; i++) {
        int col = i % GRID_COLS;
        int row = i / GRID_COLS;

        lv_obj_t *cont = lv_obj_create(s_grid);
        lv_obj_set_size(cont, cellW - 12, cellH - 10);  // 184 x 218
        lv_obj_set_pos(cont, col * cellW + 6, row * cellH + 5);
        lv_obj_set_style_bg_color(cont, lv_color_hex(theme::kBgCard), 0);
        lv_obj_set_style_bg_opa(cont, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(cont, 2, 0);
        lv_obj_set_style_border_color(cont, lv_color_hex(theme::kBgCard), 0);
        lv_obj_set_style_border_color(cont, lv_color_hex(theme::kAccentBlue), LV_STATE_PRESSED);
        lv_obj_set_style_radius(cont, 16, 0);
        lv_obj_set_style_pad_all(cont, 6, 0);
        lv_obj_set_scrollable(cont, false);
        lv_obj_set_clickable(cont, true);
        lv_obj_set_gesture_bubble(cont, true);
        lv_obj_set_hidden(cont, true);

        // Child 0: 160x160 1:1 cover image (zero scaling)
        lv_obj_t *img = lv_image_create(cont);
        lv_obj_set_size(img, THUMB_SIZE, THUMB_SIZE);
        lv_obj_set_style_bg_color(img, lv_color_hex(theme::kBgElevated), 0);
        lv_obj_set_style_bg_opa(img, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(img, 10, 0);
        lv_obj_set_style_clip_corner(img, true, 0);
        lv_obj_align(img, LV_ALIGN_TOP_MID, 0, 2);

        // Child 1: clean 2-line title below artwork
        lv_obj_t *lbl = lv_label_create(cont);
        lv_label_set_long_mode(lbl, LV_LABEL_LONG_DOT);
        lv_obj_set_size(lbl, 168, 36);
        lv_obj_set_style_text_color(lbl, lv_color_hex(theme::kTextPrimary), 0);
        lv_obj_set_style_text_align(lbl, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_font(lbl, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_line_space(lbl, 1, 0);
        lv_obj_align(lbl, LV_ALIGN_BOTTOM_MID, 0, -2);

        // Child 2: #N series badge
        lv_obj_t *badge = lv_label_create(cont);
        lv_label_set_text(badge, "#1");
        lv_obj_set_style_bg_color(badge, lv_color_hex(theme::kAccentGreen), 0);
        lv_obj_set_style_bg_opa(badge, LV_OPA_COVER, 0);
        lv_obj_set_style_text_color(badge, lv_color_white(), 0);
        lv_obj_set_style_text_font(badge, &lv_font_montserrat_12, 0);
        lv_obj_set_style_pad_hor(badge, 7, 0);
        lv_obj_set_style_pad_ver(badge, 3, 0);
        lv_obj_set_style_radius(badge, 8, 0);
        lv_obj_align_to(badge, img, LV_ALIGN_TOP_RIGHT, -4, 4);
        lv_obj_set_hidden(badge, true);

        // Tap -> detail page; long-press -> instant play
        lv_obj_add_event_cb(cont, [](lv_event_t *e) {
            lv_obj_t *obj = (lv_obj_t *)lv_event_get_target(e);
            int idx = -1;
            for (int k = 0; k < PAGE_SIZE; k++) {
                if (lv_obj_get_child(s_grid, k) == obj) { idx = k; break; }
            }
            if (idx >= 0 && !s_slotId[idx].empty()) {
                const char *title = (const char *)lv_obj_get_user_data(obj);
                ui_detail_open(s_slotId[idx], title ? title : "");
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

        lv_obj_add_event_cb(cont, [](lv_event_t *e) {
            char *t = (char *)lv_obj_get_user_data((lv_obj_t *)lv_event_get_target(e));
            if (t) free(t);
        }, LV_EVENT_DELETE, nullptr);
    }

    // ---- Alphabet Quick-Jump Rail ----
    lv_obj_t *rail = lv_obj_create(scr);
    lv_obj_set_size(rail, kRailW, kGridH);
    lv_obj_align(rail, LV_ALIGN_TOP_RIGHT, 0, kTopBarH);
    lv_obj_set_style_bg_color(rail, lv_color_hex(theme::kBgBar), 0);
    lv_obj_set_style_bg_opa(rail, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(rail, 0, 0);
    lv_obj_set_style_radius(rail, 0, 0);
    lv_obj_set_style_pad_ver(rail, 4, 0);
    lv_obj_set_style_pad_hor(rail, 0, 0);
    lv_obj_set_scrollable(rail, false);
    lv_obj_set_flex_flow(rail, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(rail, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    for (char c = 'A'; c <= 'Z'; c++) {
        lv_obj_t *ll = lv_label_create(rail);
        char s[2] = { c, 0 };
        lv_label_set_text(ll, s);
        lv_obj_set_style_text_color(ll, lv_color_hex(theme::kTextMuted), 0);
        lv_obj_set_style_text_font(ll, &lv_font_montserrat_12, 0);
        lv_obj_set_width(ll, kRailW);
        lv_obj_set_style_text_align(ll, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_clickable(ll, true);
        lv_obj_set_ext_click_area(ll, 6);
        lv_obj_set_user_data(ll, (void *)(intptr_t)c);
        lv_obj_add_event_cb(ll, [](lv_event_t *e) {
            lv_obj_t *t = (lv_obj_t *)lv_event_get_target(e);
            char letter = (char)(intptr_t)lv_obj_get_user_data(t);
            jumpToLetter(letter);
        }, LV_EVENT_CLICKED, nullptr);
    }

    ui_grid_update_filter_buttons();
    ui_grid_update_now_playing();
    ESP_LOGI(TAG, "9-inch 5x2 grid initialized");
}
