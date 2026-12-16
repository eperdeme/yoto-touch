// ui_modals.cpp — Player Controls modal (with multi-player switching & volume
// slider), Browse (Series & Authors) modal, and 5-tap Developer/Settings modal.
#include "ui_internal.h"
#include "ui_theme.h"

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "esp_heap_caps.h"
#include "esp_idf_version.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lvgl.h"

#include "app/app_state.h"
#include "app/config.h"
#include "board/board.h"
#include "net/net_task.h"
#include "net/yoto_api.h"
#include "storage/sd_cache.h"

// =====================================================================
// 1. Player Controls Modal
// =====================================================================

static lv_obj_t *s_npModal = nullptr;
static lv_obj_t *s_npVolLbl = nullptr;
static lv_obj_t *s_npVolSlider = nullptr;
static lv_obj_t *s_npPlayPauseBtn = nullptr;
static lv_obj_t *s_npPlayPauseLbl = nullptr;
static lv_obj_t *s_npDevRow = nullptr;
static std::vector<YotoDevice> s_cachedDevices;

static void dismissNpModal() {
    if (s_npModal) {
        lv_obj_delete_async(s_npModal);
        s_npModal = nullptr;
    }
    s_npVolLbl = nullptr;
    s_npVolSlider = nullptr;
    s_npPlayPauseBtn = nullptr;
    s_npPlayPauseLbl = nullptr;
    s_npDevRow = nullptr;
}

static void updateNpVolumeWidgets() {
    if (s_npVolLbl) {
        if (g_app.maxVolumeKnown && g_app.maxVolumeLimit < 100) {
            lv_label_set_text_fmt(s_npVolLbl, "%d%% (max %d%%)", g_app.volume, g_app.maxVolumeLimit);
        } else {
            lv_label_set_text_fmt(s_npVolLbl, "%d%%", g_app.volume);
        }
    }
    if (s_npVolSlider) {
        lv_slider_set_range(s_npVolSlider, 0, g_app.maxVolumeLimit);
        lv_slider_set_value(s_npVolSlider, g_app.volume, LV_ANIM_OFF);
    }
}

static void updateNpPlayPauseBtn() {
    if (!s_npPlayPauseBtn || !s_npPlayPauseLbl) return;
    if (g_app.isPlaying) {
        lv_label_set_text(s_npPlayPauseLbl, LV_SYMBOL_PAUSE "  Pause");
        lv_obj_set_style_bg_color(s_npPlayPauseBtn, lv_color_hex(theme::kBgElevated), 0);
    } else {
        lv_label_set_text(s_npPlayPauseLbl, LV_SYMBOL_PLAY "  Resume");
        lv_obj_set_style_bg_color(s_npPlayPauseBtn, lv_color_hex(theme::kAccentGreen), 0);
    }
}

static void rebuildDevicePills() {
    if (!s_npDevRow) return;
    lv_obj_clean(s_npDevRow);

    std::string activeId = yotoGetDeviceId();
    if (s_cachedDevices.empty()) {
        lv_obj_t *lbl = lv_label_create(s_npDevRow);
        std::string name = yotoGetDeviceName();
        lv_label_set_text(lbl, name.empty() ? "No players found" : name.c_str());
        lv_obj_set_style_text_font(lbl, &lv_font_montserrat_16, 0);
        lv_obj_set_style_text_color(lbl, lv_color_hex(theme::kTextMuted), 0);
        return;
    }

    for (size_t i = 0; i < s_cachedDevices.size(); i++) {
        const YotoDevice &d = s_cachedDevices[i];
        bool selected = (d.deviceId == activeId);

        lv_obj_t *b = lv_button_create(s_npDevRow);
        lv_obj_set_size(b, LV_SIZE_CONTENT, 40);
        lv_obj_set_style_pad_hor(b, 14, 0);
        lv_obj_set_style_radius(b, 20, 0);
        lv_obj_set_style_shadow_width(b, 0, 0);
        lv_obj_set_style_bg_color(
            b, lv_color_hex(selected ? theme::kAccentBlue : theme::kBgElevated), 0);
        lv_obj_set_user_data(b, (void *)(intptr_t)i);

        lv_obj_t *l = lv_label_create(b);
        std::string txt = d.name + (d.online ? "  " LV_SYMBOL_OK : "  (off)");
        lv_label_set_text(l, txt.c_str());
        lv_obj_set_style_text_font(l, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(l, lv_color_white(), 0);
        lv_obj_center(l);

        lv_obj_add_event_cb(b, [](lv_event_t *e) {
            size_t idx = (size_t)(intptr_t)lv_obj_get_user_data((lv_obj_t *)lv_event_get_target(e));
            if (idx < s_cachedDevices.size()) {
                yotoSetDevice(s_cachedDevices[idx].deviceId, s_cachedDevices[idx].name);
                rebuildDevicePills();
                ui_grid_update_now_playing();
                net_fetch_device_state();
            }
        }, LV_EVENT_CLICKED, nullptr);
    }
}

void ui_modals_on_devices(const std::vector<YotoDevice> &devs) {
    s_cachedDevices = devs;
    rebuildDevicePills();
}

void ui_modals_on_device_state(const YotoDeviceState &) {
    updateNpVolumeWidgets();
    updateNpPlayPauseBtn();
}

void ui_modals_open_player() {
    if (s_npModal) return;

    s_npModal = lv_obj_create(lv_screen_active());
    lv_obj_set_size(s_npModal, 680, 400);
    lv_obj_center(s_npModal);
    lv_obj_set_style_bg_color(s_npModal, lv_color_hex(theme::kBgBar), 0);
    lv_obj_set_style_bg_opa(s_npModal, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(s_npModal, lv_color_hex(theme::kAccentGreen), 0);
    lv_obj_set_style_border_width(s_npModal, 2, 0);
    lv_obj_set_style_radius(s_npModal, 20, 0);
    lv_obj_set_style_pad_all(s_npModal, 24, 0);
    lv_obj_set_scrollable(s_npModal, false);

    lv_obj_t *hdr = lv_label_create(s_npModal);
    lv_label_set_text(hdr, LV_SYMBOL_AUDIO "  Player Controls");
    lv_obj_set_style_text_font(hdr, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(hdr, lv_color_hex(theme::kTextPrimary), 0);
    lv_obj_align(hdr, LV_ALIGN_TOP_LEFT, 0, 0);

    lv_obj_t *closeBtn = lv_button_create(s_npModal);
    lv_obj_set_size(closeBtn, 96, 44);
    lv_obj_align(closeBtn, LV_ALIGN_TOP_RIGHT, 0, 0);
    lv_obj_set_style_bg_color(closeBtn, lv_color_hex(theme::kBgElevated), 0);
    lv_obj_set_style_radius(closeBtn, 12, 0);
    lv_obj_set_style_shadow_width(closeBtn, 0, 0);
    lv_obj_add_event_cb(closeBtn, [](lv_event_t *) { dismissNpModal(); }, LV_EVENT_CLICKED, nullptr);
    lv_obj_t *cl = lv_label_create(closeBtn);
    lv_label_set_text(cl, "Close");
    lv_obj_set_style_text_font(cl, &lv_font_montserrat_16, 0);
    lv_obj_center(cl);

    // Player selector row
    s_npDevRow = lv_obj_create(s_npModal);
    lv_obj_set_size(s_npDevRow, 632, 48);
    lv_obj_align(s_npDevRow, LV_ALIGN_TOP_LEFT, 0, 52);
    lv_obj_set_style_bg_opa(s_npDevRow, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_npDevRow, 0, 0);
    lv_obj_set_style_pad_all(s_npDevRow, 0, 0);
    lv_obj_set_style_pad_column(s_npDevRow, 10, 0);
    lv_obj_set_flex_flow(s_npDevRow, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_npDevRow, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    rebuildDevicePills();

    // Volume row
    lv_obj_t *vHdr = lv_label_create(s_npModal);
    lv_label_set_text(vHdr, "Volume");
    lv_obj_set_style_text_color(vHdr, lv_color_hex(theme::kTextMuted), 0);
    lv_obj_set_style_text_font(vHdr, &lv_font_montserrat_18, 0);
    lv_obj_align(vHdr, LV_ALIGN_TOP_LEFT, 0, 120);

    s_npVolLbl = lv_label_create(s_npModal);
    lv_obj_set_style_text_color(s_npVolLbl, lv_color_white(), 0);
    lv_obj_set_style_text_font(s_npVolLbl, &lv_font_montserrat_20, 0);
    lv_obj_align(s_npVolLbl, LV_ALIGN_TOP_RIGHT, 0, 118);

    lv_obj_t *minBtn = lv_button_create(s_npModal);
    lv_obj_set_size(minBtn, 64, 52);
    lv_obj_align(minBtn, LV_ALIGN_TOP_LEFT, 0, 156);
    lv_obj_set_style_bg_color(minBtn, lv_color_hex(theme::kBgElevated), 0);
    lv_obj_set_style_radius(minBtn, 12, 0);
    lv_obj_set_style_shadow_width(minBtn, 0, 0);
    lv_obj_t *ml = lv_label_create(minBtn);
    lv_label_set_text(ml, LV_SYMBOL_MINUS);
    lv_obj_set_style_text_font(ml, &lv_font_montserrat_20, 0);
    lv_obj_center(ml);
    lv_obj_add_event_cb(minBtn, [](lv_event_t *) {
        g_app.volume = std::max(0, std::min(g_app.maxVolumeLimit, g_app.volume - 10));
        updateNpVolumeWidgets();
        net_set_volume(g_app.volume);
    }, LV_EVENT_CLICKED, nullptr);

    s_npVolSlider = lv_slider_create(s_npModal);
    lv_obj_set_size(s_npVolSlider, 468, 22);
    lv_obj_align(s_npVolSlider, LV_ALIGN_TOP_MID, 0, 171);
    lv_obj_set_style_bg_color(s_npVolSlider, lv_color_hex(theme::kBgElevated), LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_npVolSlider, lv_color_hex(theme::kAccentBlue), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s_npVolSlider, lv_color_white(), LV_PART_KNOB);
    lv_obj_set_style_pad_all(s_npVolSlider, 8, LV_PART_KNOB);
    lv_obj_add_event_cb(s_npVolSlider, [](lv_event_t *) {
        if (!s_npVolSlider) return;
        g_app.volume = lv_slider_get_value(s_npVolSlider);
        if (s_npVolLbl) {
            lv_label_set_text_fmt(s_npVolLbl, "%d%%", g_app.volume);
        }
    }, LV_EVENT_VALUE_CHANGED, nullptr);
    lv_obj_add_event_cb(s_npVolSlider, [](lv_event_t *) {
        if (!s_npVolSlider) return;
        g_app.volume = lv_slider_get_value(s_npVolSlider);
        updateNpVolumeWidgets();
        net_set_volume(g_app.volume);
    }, LV_EVENT_RELEASED, nullptr);

    lv_obj_t *plsBtn = lv_button_create(s_npModal);
    lv_obj_set_size(plsBtn, 64, 52);
    lv_obj_align(plsBtn, LV_ALIGN_TOP_RIGHT, 0, 156);
    lv_obj_set_style_bg_color(plsBtn, lv_color_hex(theme::kBgElevated), 0);
    lv_obj_set_style_radius(plsBtn, 12, 0);
    lv_obj_set_style_shadow_width(plsBtn, 0, 0);
    lv_obj_t *pl = lv_label_create(plsBtn);
    lv_label_set_text(pl, LV_SYMBOL_PLUS);
    lv_obj_set_style_text_font(pl, &lv_font_montserrat_20, 0);
    lv_obj_center(pl);
    lv_obj_add_event_cb(plsBtn, [](lv_event_t *) {
        g_app.volume = std::max(0, std::min(g_app.maxVolumeLimit, g_app.volume + 10));
        updateNpVolumeWidgets();
        net_set_volume(g_app.volume);
    }, LV_EVENT_CLICKED, nullptr);

    updateNpVolumeWidgets();

    // Playback buttons
    s_npPlayPauseBtn = lv_button_create(s_npModal);
    lv_obj_set_size(s_npPlayPauseBtn, 296, 68);
    lv_obj_set_style_radius(s_npPlayPauseBtn, 16, 0);
    lv_obj_set_style_shadow_width(s_npPlayPauseBtn, 0, 0);
    lv_obj_align(s_npPlayPauseBtn, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    s_npPlayPauseLbl = lv_label_create(s_npPlayPauseBtn);
    lv_obj_set_style_text_font(s_npPlayPauseLbl, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(s_npPlayPauseLbl, lv_color_white(), 0);
    lv_obj_center(s_npPlayPauseLbl);
    lv_obj_add_event_cb(s_npPlayPauseBtn, [](lv_event_t *) {
        if (g_app.isPlaying) {
            net_pause();
            g_app.isPlaying = false;
        } else {
            net_resume();
            g_app.isPlaying = true;
        }
        updateNpPlayPauseBtn();
        ui_grid_update_now_playing();
    }, LV_EVENT_CLICKED, nullptr);
    updateNpPlayPauseBtn();

    lv_obj_t *stopBtn = lv_button_create(s_npModal);
    lv_obj_set_size(stopBtn, 296, 68);
    lv_obj_set_style_bg_color(stopBtn, lv_color_hex(theme::kAccentRed), 0);
    lv_obj_set_style_radius(stopBtn, 16, 0);
    lv_obj_set_style_shadow_width(stopBtn, 0, 0);
    lv_obj_align(stopBtn, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    lv_obj_t *sl = lv_label_create(stopBtn);
    lv_label_set_text(sl, LV_SYMBOL_STOP "  Stop");
    lv_obj_set_style_text_font(sl, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(sl, lv_color_white(), 0);
    lv_obj_center(sl);
    lv_obj_add_event_cb(stopBtn, [](lv_event_t *) {
        net_stop();
        g_app.nowPlayingId.clear();
        g_app.nowPlayingTitle.clear();
        g_app.isPlaying = false;
        ui_grid_update_now_playing();
        dismissNpModal();
    }, LV_EVENT_CLICKED, nullptr);

    net_fetch_devices();
}

// =====================================================================
// 2. Browse Modal (Series & Authors)
// =====================================================================

static lv_obj_t *s_browseModal = nullptr;
static lv_obj_t *s_browseList = nullptr;
static lv_obj_t *s_tabSeriesBtn = nullptr;
static lv_obj_t *s_tabAuthorsBtn = nullptr;
static bool s_browseAuthorsTab = false;

static void freeUserStrCb(lv_event_t *e) {
    char *s = (char *)lv_event_get_user_data(e);
    if (s) free(s);
}

static void dismissBrowseModal() {
    if (s_browseModal) {
        lv_obj_delete_async(s_browseModal);
        s_browseModal = nullptr;
    }
    s_browseList = nullptr;
    s_tabSeriesBtn = nullptr;
    s_tabAuthorsBtn = nullptr;
}

static void populateBrowseList() {
    if (!s_browseList) return;
    lv_obj_clean(s_browseList);

    if (s_tabSeriesBtn && s_tabAuthorsBtn) {
        lv_obj_set_style_bg_color(
            s_tabSeriesBtn,
            lv_color_hex(!s_browseAuthorsTab ? theme::kAccentPurple : theme::kBgElevated), 0);
        lv_obj_set_style_bg_color(
            s_tabAuthorsBtn,
            lv_color_hex(s_browseAuthorsTab ? theme::kAccentBlue : theme::kBgElevated), 0);
    }

    auto addEmptyMsg = [&](const char *msg) {
        lv_obj_t *l = lv_label_create(s_browseList);
        lv_label_set_text(l, msg);
        lv_obj_set_style_text_font(l, &lv_font_montserrat_18, 0);
        lv_obj_set_style_text_color(l, lv_color_hex(theme::kTextMuted), 0);
        lv_obj_set_style_pad_all(l, 16, 0);
    };

    auto addRowBtn = [&](const char *icon, const char *txt, uint32_t bg, uint32_t fg) {
        lv_obj_t *b = lv_button_create(s_browseList);
        lv_obj_set_size(b, LV_PCT(100), 54);
        lv_obj_set_style_bg_color(b, lv_color_hex(bg), 0);
        lv_obj_set_style_radius(b, 12, 0);
        lv_obj_set_style_shadow_width(b, 0, 0);
        lv_obj_set_style_pad_hor(b, 18, 0);
        lv_obj_t *l = lv_label_create(b);
        std::string full = std::string(icon) + "   " + txt;
        lv_label_set_text(l, full.c_str());
        lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
        lv_obj_set_width(l, BOARD_LCD_H_RES - 80);
        lv_obj_set_style_text_font(l, &lv_font_montserrat_16, 0);
        lv_obj_set_style_text_color(l, lv_color_hex(fg), 0);
        lv_obj_align(l, LV_ALIGN_LEFT_MID, 0, 0);
        return b;
    };

    if (!s_browseAuthorsTab) {
        auto series = app_state_build_series(true);
        if (series.empty()) {
            addEmptyMsg("No series detected in your library");
            return;
        }
        for (const auto &s : series) {
            char hdrTxt[128];
            snprintf(hdrTxt, sizeof(hdrTxt), "%s  (%d books — tap to filter)", s.name.c_str(), s.count);
            lv_obj_t *h = addRowBtn(LV_SYMBOL_LIST, hdrTxt, theme::kBgElevated, theme::kAccentBlue);
            char *ns = strdup(s.name.c_str());
            lv_obj_add_event_cb(h, [](lv_event_t *e) {
                const char *name = (const char *)lv_event_get_user_data(e);
                g_app.currentSeries = name ? name : "";
                g_app.currentAuthor.clear();
                g_app.currentSource.clear();
                dismissBrowseModal();
                ui_grid_apply_view(0);
            }, LV_EVENT_CLICKED, ns);
            lv_obj_add_event_cb(h, freeUserStrCb, LV_EVENT_DELETE, ns);

            for (const auto &c : s.cards) {
                char row[144];
                if (c.sequenceNumber > 0) snprintf(row, sizeof(row), "  #%d  %s", c.sequenceNumber, c.title.c_str());
                else                      snprintf(row, sizeof(row), "  %s", c.title.c_str());
                lv_obj_t *b = addRowBtn(LV_SYMBOL_PLAY, row, theme::kBgCard, theme::kTextPrimary);
                char *cid = strdup(c.id.c_str());
                lv_obj_add_event_cb(b, [](lv_event_t *e) {
                    const char *id = (const char *)lv_event_get_user_data(e);
                    if (id && id[0]) {
                        std::string cardId(id);
                        dismissBrowseModal();
                        ui_play_card_now(cardId);
                    }
                }, LV_EVENT_CLICKED, cid);
                lv_obj_add_event_cb(b, freeUserStrCb, LV_EVENT_DELETE, cid);
            }
        }
    } else {
        auto authors = app_state_build_authors();
        if (authors.empty()) {
            addEmptyMsg("No authors found");
            return;
        }
        for (const auto &a : authors) {
            char row[128];
            snprintf(row, sizeof(row), "%s  (%d)", a.name.c_str(), a.count);
            lv_obj_t *b = addRowBtn(LV_SYMBOL_EDIT, row, theme::kBgCard, theme::kTextPrimary);
            char *ns = strdup(a.name.c_str());
            lv_obj_add_event_cb(b, [](lv_event_t *e) {
                const char *name = (const char *)lv_event_get_user_data(e);
                g_app.currentAuthor = name ? name : "";
                g_app.currentSeries.clear();
                g_app.currentSource.clear();
                dismissBrowseModal();
                ui_grid_apply_view(0);
            }, LV_EVENT_CLICKED, ns);
            lv_obj_add_event_cb(b, freeUserStrCb, LV_EVENT_DELETE, ns);
        }
    }
}

void ui_modals_open_browse(bool startOnAuthors) {
    if (s_browseModal) return;
    s_browseAuthorsTab = startOnAuthors;

    s_browseModal = lv_obj_create(lv_screen_active());
    lv_obj_set_size(s_browseModal, BOARD_LCD_H_RES, BOARD_LCD_V_RES);
    lv_obj_align(s_browseModal, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_set_style_bg_color(s_browseModal, lv_color_hex(theme::kBgCanvas), 0);
    lv_obj_set_style_bg_opa(s_browseModal, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_browseModal, 0, 0);
    lv_obj_set_style_radius(s_browseModal, 0, 0);
    lv_obj_set_style_pad_all(s_browseModal, 0, 0);
    lv_obj_set_scrollable(s_browseModal, false);

    lv_obj_t *hdr = lv_obj_create(s_browseModal);
    lv_obj_set_size(hdr, BOARD_LCD_H_RES, 68);
    lv_obj_align(hdr, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_set_style_bg_color(hdr, lv_color_hex(theme::kBgBar), 0);
    lv_obj_set_style_border_width(hdr, 0, 0);
    lv_obj_set_style_radius(hdr, 0, 0);
    lv_obj_set_style_pad_all(hdr, 0, 0);
    lv_obj_set_scrollable(hdr, false);

    lv_obj_t *t = lv_label_create(hdr);
    lv_label_set_text(t, "Browse Library");
    lv_obj_set_style_text_color(t, lv_color_hex(theme::kTextPrimary), 0);
    lv_obj_set_style_text_font(t, &lv_font_montserrat_24, 0);
    lv_obj_align(t, LV_ALIGN_LEFT_MID, 24, 0);

    auto mkTab = [&](const char *lbl, int x, bool authorsTab) {
        lv_obj_t *b = lv_button_create(hdr);
        lv_obj_set_size(b, 140, 44);
        lv_obj_set_style_radius(b, 12, 0);
        lv_obj_set_style_shadow_width(b, 0, 0);
        lv_obj_align(b, LV_ALIGN_LEFT_MID, x, 0);
        lv_obj_t *l = lv_label_create(b);
        lv_label_set_text(l, lbl);
        lv_obj_set_style_text_font(l, &lv_font_montserrat_16, 0);
        lv_obj_center(l);
        lv_obj_add_event_cb(b, [](lv_event_t *e) {
            s_browseAuthorsTab = (lv_event_get_user_data(e) != nullptr);
            populateBrowseList();
        }, LV_EVENT_CLICKED, authorsTab ? (void *)1 : nullptr);
        return b;
    };
    s_tabSeriesBtn  = mkTab(LV_SYMBOL_LIST " Series", 240, false);
    s_tabAuthorsBtn = mkTab(LV_SYMBOL_EDIT " Authors", 394, true);

    lv_obj_t *allBtn = lv_button_create(hdr);
    lv_obj_set_size(allBtn, 128, 44);
    lv_obj_set_style_bg_color(allBtn, lv_color_hex(theme::kBgElevated), 0);
    lv_obj_set_style_radius(allBtn, 12, 0);
    lv_obj_set_style_shadow_width(allBtn, 0, 0);
    lv_obj_align(allBtn, LV_ALIGN_RIGHT_MID, -130, 0);
    lv_obj_t *al = lv_label_create(allBtn);
    lv_label_set_text(al, "Show All");
    lv_obj_set_style_text_font(al, &lv_font_montserrat_16, 0);
    lv_obj_center(al);
    lv_obj_add_event_cb(allBtn, [](lv_event_t *) {
        g_app.currentAuthor.clear();
        g_app.currentSeries.clear();
        g_app.currentSource.clear();
        dismissBrowseModal();
        ui_grid_apply_view(0);
    }, LV_EVENT_CLICKED, nullptr);

    lv_obj_t *closeBtn = lv_button_create(hdr);
    lv_obj_set_size(closeBtn, 100, 44);
    lv_obj_set_style_bg_color(closeBtn, lv_color_hex(theme::kBgElevated), 0);
    lv_obj_set_style_radius(closeBtn, 12, 0);
    lv_obj_set_style_shadow_width(closeBtn, 0, 0);
    lv_obj_align(closeBtn, LV_ALIGN_RIGHT_MID, -16, 0);
    lv_obj_t *cl = lv_label_create(closeBtn);
    lv_label_set_text(cl, "Close");
    lv_obj_set_style_text_font(cl, &lv_font_montserrat_16, 0);
    lv_obj_center(cl);
    lv_obj_add_event_cb(closeBtn, [](lv_event_t *) { dismissBrowseModal(); }, LV_EVENT_CLICKED, nullptr);

    s_browseList = lv_obj_create(s_browseModal);
    lv_obj_set_size(s_browseList, BOARD_LCD_H_RES, BOARD_LCD_V_RES - 68);
    lv_obj_align(s_browseList, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_bg_color(s_browseList, lv_color_hex(theme::kBgCanvas), 0);
    lv_obj_set_style_border_width(s_browseList, 0, 0);
    lv_obj_set_style_radius(s_browseList, 0, 0);
    lv_obj_set_style_pad_all(s_browseList, 14, 0);
    lv_obj_set_style_pad_row(s_browseList, 8, 0);
    lv_obj_set_flex_flow(s_browseList, LV_FLEX_FLOW_COLUMN);

    populateBrowseList();
}

// =====================================================================
// 3. Developer & Settings Modal (5-tap hidden)
// =====================================================================

static lv_obj_t *s_devModal = nullptr;
static lv_obj_t *s_devLog = nullptr;
static lv_obj_t *s_devBlLbl = nullptr;
static lv_obj_t *s_devBlSlider = nullptr;

static void dismissDevModal() {
    if (s_devModal) {
        lv_obj_delete_async(s_devModal);
        s_devModal = nullptr;
    }
    s_devLog = nullptr;
    s_devBlLbl = nullptr;
    s_devBlSlider = nullptr;
}

static void populateDevTelemetry() {
    if (!s_devLog) return;

    char buf[1024];
    int pos = 0;
    auto addLine = [&](const char *fmt, ...) {
        if (pos >= (int)sizeof(buf) - 1) return;
        va_list ap;
        va_start(ap, fmt);
        int n = vsnprintf(buf + pos, sizeof(buf) - (size_t)pos, fmt, ap);
        va_end(ap);
        if (n > 0) pos += std::min(n, (int)sizeof(buf) - 1 - pos);
    };

    char ip[24] = "";
    board_wifi_ip(ip, sizeof(ip));
    addLine("Hardware: CrowPanel 9\" ESP32-P4 (IDF %s)\n", esp_get_idf_version());
    addLine("WiFi: %s  IP=%s  RSSI=%d dBm\n",
            board_wifi_connected() ? "connected" : "offline",
            ip[0] ? ip : "-", board_wifi_rssi());
    addLine("Player: %s (%s)\n",
            yotoGetDeviceName().empty() ? "(none)" : yotoGetDeviceName().c_str(),
            yotoGetDeviceId().empty() ? "-" : yotoGetDeviceId().c_str());

    sdcache::Stats st;
    if (sdcache::stats(st)) {
        addLine("SD: %lluMB free / %lluMB  manifest=%s\n",
                (unsigned long long)st.freeMB, (unsigned long long)st.totalMB,
                st.manifestPresent ? "yes" : "no");
        addLine("SD covers: 160px=%u  320px=%u  (%llu KB)\n",
                (unsigned)st.coverCount, (unsigned)st.detailCoverCount,
                (unsigned long long)(st.coverBytes / 1024ULL));
    } else {
        addLine("SD: not mounted\n");
    }

    multi_heap_info_t l2 = {}, ps = {};
    heap_caps_get_info(&l2, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    heap_caps_get_info(&ps, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    addLine("L2MEM: free=%uK  big=%uK  min=%uK\n",
            (unsigned)(l2.total_free_bytes / 1024),
            (unsigned)(l2.largest_free_block / 1024),
            (unsigned)(l2.minimum_free_bytes / 1024));
    addLine("PSRAM: free=%uK  big=%uK  min=%uK\n",
            (unsigned)(ps.total_free_bytes / 1024),
            (unsigned)(ps.largest_free_block / 1024),
            (unsigned)(ps.minimum_free_bytes / 1024));

    size_t covCnt = cover_cache_count();
    YotoApiMemoryStats apiStats = yotoApiMemoryStats();
    addLine("LRU covers: %u/%d (%u KB)\n",
            (unsigned)covCnt, COVER_CACHE_MAX_RESIDENT,
            (unsigned)((covCnt * THUMB_BYTES) / 1024));
    addLine("Library: %u cards (view %u)  JSON=%uK\n",
            (unsigned)g_app.libraryCards.size(), (unsigned)g_app.visibleCardIdx.size(),
            (unsigned)(apiStats.lastLibraryBodyBytes / 1024));
    addLine("Stacks HWM: ui=%u  net=%u\n",
            (unsigned)uxTaskGetStackHighWaterMark(nullptr),
            (unsigned)net_task_stack_hwm());

    lv_label_set_text(s_devLog, buf);
}

void ui_modals_open_dev() {
    if (s_devModal) return;

    s_devModal = lv_obj_create(lv_screen_active());
    lv_obj_set_size(s_devModal, 860, 520);
    lv_obj_center(s_devModal);
    lv_obj_set_style_bg_color(s_devModal, lv_color_hex(theme::kBgBar), 0);
    lv_obj_set_style_bg_opa(s_devModal, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(s_devModal, lv_color_hex(theme::kAccentRed), 0);
    lv_obj_set_style_border_width(s_devModal, 2, 0);
    lv_obj_set_style_radius(s_devModal, 20, 0);
    lv_obj_set_style_pad_all(s_devModal, 24, 0);
    lv_obj_set_scrollable(s_devModal, false);

    lv_obj_t *t = lv_label_create(s_devModal);
    lv_label_set_text(t, "Developer & Settings");
    lv_obj_set_style_text_font(t, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(t, lv_color_hex(theme::kAccentRed), 0);
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, 0, 0);

    // Left column: Brightness + actions
    lv_obj_t *blTitle = lv_label_create(s_devModal);
    lv_label_set_text(blTitle, "Screen Brightness");
    lv_obj_set_style_text_font(blTitle, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(blTitle, lv_color_hex(theme::kTextPrimary), 0);
    lv_obj_align(blTitle, LV_ALIGN_TOP_LEFT, 0, 48);

    s_devBlLbl = lv_label_create(s_devModal);
    lv_label_set_text_fmt(s_devBlLbl, "%d%%", (int)g_app.brightness);
    lv_obj_set_style_text_font(s_devBlLbl, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(s_devBlLbl, lv_color_hex(theme::kAccentBlue), 0);
    lv_obj_align(s_devBlLbl, LV_ALIGN_TOP_LEFT, 236, 48);

    s_devBlSlider = lv_slider_create(s_devModal);
    lv_obj_set_size(s_devBlSlider, 280, 20);
    lv_obj_align(s_devBlSlider, LV_ALIGN_TOP_LEFT, 0, 82);
    lv_slider_set_range(s_devBlSlider, 10, 100);
    lv_slider_set_value(s_devBlSlider, g_app.brightness, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(s_devBlSlider, lv_color_hex(theme::kBgElevated), LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_devBlSlider, lv_color_hex(theme::kAccentBlue), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s_devBlSlider, lv_color_white(), LV_PART_KNOB);
    lv_obj_add_event_cb(s_devBlSlider, [](lv_event_t *) {
        if (!s_devBlSlider) return;
        g_app.brightness = (uint8_t)lv_slider_get_value(s_devBlSlider);
        board_backlight_set(g_app.brightness);
        if (s_devBlLbl) lv_label_set_text_fmt(s_devBlLbl, "%d%%", (int)g_app.brightness);
    }, LV_EVENT_VALUE_CHANGED, nullptr);
    lv_obj_add_event_cb(s_devBlSlider, [](lv_event_t *) {
        app_state_save_brightness();
    }, LV_EVENT_RELEASED, nullptr);

    auto mkActionBtn = [&](const char *txt, int y, lv_event_cb_t cb, uint32_t col) {
        lv_obj_t *b = lv_button_create(s_devModal);
        lv_obj_set_size(b, 280, 48);
        lv_obj_set_style_bg_color(b, lv_color_hex(col), 0);
        lv_obj_set_style_radius(b, 12, 0);
        lv_obj_set_style_shadow_width(b, 0, 0);
        lv_obj_align(b, LV_ALIGN_TOP_LEFT, 0, y);
        lv_obj_t *l = lv_label_create(b);
        lv_label_set_text(l, txt);
        lv_obj_set_style_text_font(l, &lv_font_montserrat_16, 0);
        lv_obj_center(l);
        lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, nullptr);
    };

    mkActionBtn("Refresh Library", 132, [](lv_event_t *) {
        net_fetch_manifest();
        dismissDevModal();
    }, theme::kAccentBlue);

    mkActionBtn("Refresh Telemetry", 190, [](lv_event_t *) {
        net_fetch_devices();
        populateDevTelemetry();
    }, theme::kBgElevated);

    mkActionBtn("Sign Out (Re-pair)", 248, [](lv_event_t *) {
        dismissDevModal();
        net_sign_out();
    }, theme::kAccentAmber);

    mkActionBtn("Wipe SD Cache & Reboot", 306, [](lv_event_t *) {
        cover_cache_clear(ui_grid_detach_cover_dsc);
        sdcache::purge();
        esp_restart();
    }, theme::kAccentRed);

    mkActionBtn("Close", 418, [](lv_event_t *) { dismissDevModal(); }, theme::kBgElevated);

    // Right column: live telemetry panel
    lv_obj_t *logBox = lv_obj_create(s_devModal);
    lv_obj_set_size(logBox, 500, 420);
    lv_obj_align(logBox, LV_ALIGN_TOP_RIGHT, 0, 48);
    lv_obj_set_style_bg_color(logBox, lv_color_hex(theme::kBgCanvas), 0);
    lv_obj_set_style_border_width(logBox, 1, 0);
    lv_obj_set_style_border_color(logBox, lv_color_hex(theme::kBorderMuted), 0);
    lv_obj_set_style_radius(logBox, 14, 0);
    lv_obj_set_style_pad_all(logBox, 16, 0);

    s_devLog = lv_label_create(logBox);
    lv_obj_set_width(s_devLog, 464);
    lv_label_set_long_mode(s_devLog, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_font(s_devLog, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(s_devLog, lv_color_hex(theme::kTextPrimary), 0);
    lv_obj_set_style_text_line_space(s_devLog, 6, 0);
    populateDevTelemetry();
}
