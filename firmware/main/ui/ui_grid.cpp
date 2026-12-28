// ui_grid.cpp — 1024x600 Material 3 tablet shell: left Navigation Rail,
// bottom floating dock, floating Mini-Player pill, status/5-tap dev trigger,
// and tab/theme/cover coordination across ui_home, ui_library, and ui_browse.
#include "ui_grid_internal.h"
#include "ui_internal.h"
#include "ui_theme.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>

#include "esp_log.h"
#include "lvgl.h"

#include "app/app_state.h"
#include "app/config.h"
#include "board/board.h"
#include "net/net_task.h"

static const char *TAG = "ui_grid";

static int s_activeTab = ui_shell::kTabHome;

// Shell widgets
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

// Bottom dock & Floating Mini-Player
static lv_obj_t *s_botDock = nullptr;
static lv_obj_t *s_npPill = nullptr;
static lv_obj_t *s_npImg = nullptr;
static lv_obj_t *s_npIdleBadge = nullptr;
static lv_obj_t *s_npIdleIcon = nullptr;
static lv_obj_t *s_npDot = nullptr;
static lv_obj_t *s_npTitleLbl = nullptr;
static lv_obj_t *s_npPlayerLbl = nullptr;
static lv_obj_t *s_npPlayPauseBtn = nullptr;
static lv_obj_t *s_npPlayPauseLbl = nullptr;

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

namespace ui_shell {

int active_tab() {
    return s_activeTab;
}

void select_series_and_open(int seriesIdx) {
    s_activeTab = kTabSeries;
    updateNavRailAppearance();
    home_set_visible(false);
    library_set_visible(false);
    browse_set_visible(true);
    library_hide_rail_bubble();
    browse_set_selected(seriesIdx);
    browse_refresh();
}

void apply_placeholder_tile(lv_obj_t *img, const char *id) {
    if (!img) return;
    lv_color_t c = lv_color_hsv_to_rgb(theme::hue_for_id(id), 45, 55);
    lv_obj_set_style_bg_color(img, c, 0);
    lv_obj_set_style_bg_opa(img, LV_OPA_COVER, 0);
    lv_obj_invalidate(img);
}

void bind_cover_scaled(lv_obj_t *img, const std::string &cardId, int targetPx) {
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
        apply_placeholder_tile(img, cardId.c_str());
    }
}

void rebind_cover_if_missing(lv_obj_t *img, const std::string &cardId, int targetPx) {
    if (!img || cardId.empty() || lv_image_get_src(img) != nullptr) return;
    const lv_image_dsc_t *dsc = cover_cache_get_dsc(cardId);
    if (!dsc) return;
    lv_image_cache_drop(dsc);
    bind_cover_scaled(img, cardId, targetPx);
}

}  // namespace ui_shell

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

void ui_grid_detach_cover_dsc(const lv_image_dsc_t *dsc) {
    if (!dsc) return;
    ui_shell::library_detach_cover_dsc(dsc);
    ui_shell::home_detach_cover_dsc(dsc);
    ui_shell::browse_detach_cover_dsc(dsc);
    if (s_npImg && lv_image_get_src(s_npImg) == dsc) {
        lv_image_set_src(s_npImg, nullptr);
    }
    ui_modals_detach_cover_dsc(dsc);
    lv_image_cache_drop(dsc);
}

void ui_grid_show_tab(int tab) {
    if (tab < ui_shell::kTabHome || tab > ui_shell::kTabAuthors) tab = ui_shell::kTabHome;
    s_activeTab = tab;
    updateNavRailAppearance();

    ui_shell::home_set_visible(s_activeTab == ui_shell::kTabHome);
    ui_shell::library_set_visible(s_activeTab == ui_shell::kTabLibrary);
    ui_shell::browse_set_visible(s_activeTab == ui_shell::kTabSeries || s_activeTab == ui_shell::kTabAuthors);
    ui_shell::library_hide_rail_bubble();

    if (s_activeTab == ui_shell::kTabHome) {
        ui_shell::home_refresh();
    } else if (s_activeTab == ui_shell::kTabSeries || s_activeTab == ui_shell::kTabAuthors) {
        ui_shell::browse_set_selected(0);
        ui_shell::browse_refresh();
    } else if (s_activeTab == ui_shell::kTabLibrary) {
        net_fetch_covers({});
        ui_shell::library_render();
    }
}

void ui_grid_refresh_home() {
    if (s_activeTab == ui_shell::kTabHome) {
        ui_shell::home_refresh();
    }
}

void ui_grid_render() {
    ui_shell::library_render();
}

void ui_grid_load_page(int page, int navDir) {
    ui_shell::library_load_page(page, navDir);
}

void ui_grid_go_to_page(int target, int navDir) {
    ui_shell::library_go_to_page(target, navDir);
}

void ui_grid_apply_view(int targetPage) {
    app_state_apply_view(targetPage);
    ui_shell::library_update_filter_buttons();
    ui_shell::library_clear_pending_page();
    ui_shell::library_load_page(g_app.currentPage, 1);
    if (s_activeTab == ui_shell::kTabHome) {
        ui_shell::home_refresh();
    } else if (s_activeTab == ui_shell::kTabSeries || s_activeTab == ui_shell::kTabAuthors) {
        ui_shell::browse_refresh();
    }
    ui_grid_update_now_playing();
}

void ui_grid_update_filter_buttons() {
    ui_shell::library_update_filter_buttons();
}

void ui_grid_update_now_playing() {
    const auto &p = theme::current();
    ui_shell::library_update_active_borders();
    ui_shell::home_update_active_borders();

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

    ui_shell::home_apply_theme();
    ui_shell::library_apply_theme();
    ui_shell::browse_apply_theme();

    if (s_botDock) lv_obj_set_style_bg_color(s_botDock, lv_color_hex(p.bgCanvas), 0);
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

    ui_grid_update_now_playing();
}

void ui_grid_set_status(const char *text) {
    if (s_statusLbl) lv_label_set_text(s_statusLbl, text ? text : "");
}

void ui_grid_on_covers_ready(bool batchDone) {
    ui_shell::home_on_covers_ready();
    ui_shell::browse_on_covers_ready();
    ui_shell::library_on_covers_ready();
    ui_grid_update_now_playing();
    ui_modals_on_covers_ready();

    if (cover_cache_count() > COVER_CACHE_MAX_RESIDENT) {
        ui_shell::home_touch_lru_covers();
        ui_shell::browse_touch_lru_covers();
        int keepStart = std::max(0, (g_app.currentPage - 1) * PAGE_SIZE);
        int keepEnd   = std::min((int)g_app.visibleCardIdx.size(), (g_app.currentPage + 2) * PAGE_SIZE);
        cover_cache_evict(keepStart, keepEnd, ui_grid_detach_cover_dsc);
    }

    if (batchDone && !ui_grid_is_loading()) {
        ui_grid_set_status("Ready");
    }
}

void ui_grid_on_page_covers_ready(int page) {
    ui_shell::library_on_page_covers_ready(page);
}

bool ui_grid_is_loading() {
    return ui_shell::library_is_loading();
}

bool ui_grid_has_pending_page() {
    return ui_shell::library_has_pending_page();
}

void ui_grid_create(lv_obj_t *scr) {
    s_scr = scr;
    const auto &p = theme::current();
    lv_obj_set_style_bg_color(scr, lv_color_hex(p.bgCanvas), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_set_scrollable(scr, false);
    lv_obj_set_style_pad_all(scr, 0, 0);

    // ---- 1. Left Material 3 Navigation Rail (96 x 600) ----
    s_navRail = lv_obj_create(scr);
    lv_obj_set_size(s_navRail, ui_shell::kNavRailW, BOARD_LCD_V_RES);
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
        { LV_SYMBOL_HOME,      "Home",    ui_shell::kTabHome },
        { LV_SYMBOL_DIRECTORY, "Library", ui_shell::kTabLibrary },
        { LV_SYMBOL_LIST,      "Series",  ui_shell::kTabSeries },
        { LV_SYMBOL_EDIT,      "Authors", ui_shell::kTabAuthors },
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

    // ---- 2. Bottom Floating Dock (928 x 76) ----
    s_botDock = lv_obj_create(scr);
    lv_obj_set_size(s_botDock, ui_shell::kContentW, ui_shell::kBotDockH);
    lv_obj_set_pos(s_botDock, ui_shell::kContentX, ui_shell::kContentH);
    lv_obj_set_style_bg_color(s_botDock, lv_color_hex(p.bgCanvas), 0);
    lv_obj_set_style_bg_opa(s_botDock, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_botDock, 0, 0);
    lv_obj_set_style_radius(s_botDock, 0, 0);
    lv_obj_set_style_pad_all(s_botDock, 0, 0);
    lv_obj_set_scrollable(s_botDock, false);

    // ---- 3. Views ----
    ui_shell::home_create(scr);
    ui_shell::library_create(scr, s_botDock);
    ui_shell::browse_create(scr);

    // ---- 4. Floating Mini-Player Pill ----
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

    // ---- 5. Top-Right Status Label & 5-Tap Developer Zone ----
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
    ui_grid_show_tab(ui_shell::kTabHome);
    ESP_LOGI(TAG, "9-inch Material 3 rail + Editorial Home initialized");
}
