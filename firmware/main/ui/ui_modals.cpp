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

static lv_obj_t *s_npBackdrop = nullptr;
static lv_obj_t *s_npModal = nullptr;
static lv_obj_t *s_npVolLbl = nullptr;
static lv_obj_t *s_npVolSlider = nullptr;
static lv_obj_t *s_npPlayPauseBtn = nullptr;
static lv_obj_t *s_npPlayPauseLbl = nullptr;
static lv_obj_t *s_npDevRow = nullptr;
static std::vector<YotoDevice> s_cachedDevices;

static void dismissNpModal() {
    if (s_npBackdrop) {
        lv_obj_delete_async(s_npBackdrop);
        s_npBackdrop = nullptr;
    }
    s_npModal = nullptr;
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

    s_npBackdrop = lv_obj_create(lv_screen_active());
    lv_obj_set_size(s_npBackdrop, BOARD_LCD_H_RES, BOARD_LCD_V_RES);
    lv_obj_align(s_npBackdrop, LV_ALIGN_CENTER, 0, 0);
    lv_obj_set_style_bg_color(s_npBackdrop, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_npBackdrop, LV_OPA_70, 0);
    lv_obj_set_style_border_width(s_npBackdrop, 0, 0);
    lv_obj_set_style_radius(s_npBackdrop, 0, 0);
    lv_obj_set_style_pad_all(s_npBackdrop, 0, 0);
    lv_obj_set_scrollable(s_npBackdrop, false);
    lv_obj_set_clickable(s_npBackdrop, true);
    lv_obj_set_gesture_bubble(s_npBackdrop, false);
    lv_obj_add_event_cb(s_npBackdrop, [](lv_event_t *e) {
        if (lv_event_get_target(e) == lv_event_get_current_target(e)) {
            dismissNpModal();
        }
    }, LV_EVENT_CLICKED, nullptr);

    s_npModal = lv_obj_create(s_npBackdrop);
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
        ui_note_local_playback_action();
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
        ui_note_local_playback_action();
        g_app.volume = lv_slider_get_value(s_npVolSlider);
        if (s_npVolLbl) {
            lv_label_set_text_fmt(s_npVolLbl, "%d%%", g_app.volume);
        }
    }, LV_EVENT_VALUE_CHANGED, nullptr);
    lv_obj_add_event_cb(s_npVolSlider, [](lv_event_t *) {
        if (!s_npVolSlider) return;
        ui_note_local_playback_action();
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
        ui_note_local_playback_action();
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
        ui_note_local_playback_action();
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
        ui_note_local_playback_action();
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
// 2. Browse Modal (2-Pane Series & Authors Visual Master-Detail)
// =====================================================================

static lv_obj_t *s_browseModal = nullptr;
static lv_obj_t *s_browseLeftList = nullptr;
static lv_obj_t *s_browseRightTitle = nullptr;
static lv_obj_t *s_browseRightFilterBtn = nullptr;
static lv_obj_t *s_browseRightGrid = nullptr;
static lv_obj_t *s_tabSeriesBtn = nullptr;
static lv_obj_t *s_tabAuthorsBtn = nullptr;
static bool s_browseAuthorsTab = false;
static int  s_browseSelectedIdx = 0;

static std::vector<SeriesDetail> s_browseSeries;
static std::vector<AuthorInfo>   s_browseAuthors;
static std::vector<std::string>  s_browseGridCardIds;

static void dismissBrowseModal() {
    if (s_browseModal) {
        lv_obj_delete_async(s_browseModal);
        s_browseModal = nullptr;
    }
    s_browseLeftList = nullptr;
    s_browseRightTitle = nullptr;
    s_browseRightFilterBtn = nullptr;
    s_browseRightGrid = nullptr;
    s_tabSeriesBtn = nullptr;
    s_tabAuthorsBtn = nullptr;
    s_browseSeries.clear();
    s_browseAuthors.clear();
    s_browseGridCardIds.clear();
}

static void populateBrowseRightPane() {
    if (!s_browseRightGrid) return;
    lv_obj_clean(s_browseRightGrid);
    s_browseGridCardIds.clear();

    std::vector<const CardMeta *> cards;
    std::string heading;
    if (!s_browseAuthorsTab) {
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
    if (cards.empty()) return;

    s_browseGridCardIds.reserve(cards.size());
    for (size_t i = 0; i < cards.size(); i++) {
        const CardMeta *cm = cards[i];
        s_browseGridCardIds.push_back(cm->id);

        lv_obj_t *tile = lv_obj_create(s_browseRightGrid);
        lv_obj_set_size(tile, 204, 212);
        lv_obj_set_style_bg_color(tile, lv_color_hex(theme::kBgCard), 0);
        lv_obj_set_style_bg_opa(tile, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(tile, 2, 0);
        lv_obj_set_style_border_color(tile, lv_color_hex(theme::kBgCard), 0);
        lv_obj_set_style_border_color(tile, lv_color_hex(theme::kAccentBlue), LV_STATE_PRESSED);
        lv_obj_set_style_radius(tile, 14, 0);
        lv_obj_set_style_pad_all(tile, 6, 0);
        lv_obj_set_scrollable(tile, false);
        lv_obj_set_clickable(tile, true);
        lv_obj_set_gesture_bubble(tile, true);
        lv_obj_set_user_data(tile, (void *)(intptr_t)i);

        lv_obj_t *img = lv_image_create(tile);
        lv_obj_set_size(img, 144, 144);
        lv_obj_set_style_radius(img, 10, 0);
        lv_obj_set_style_clip_corner(img, true, 0);
        lv_obj_align(img, LV_ALIGN_TOP_MID, 0, 4);
        const lv_image_dsc_t *dsc = cover_cache_get_dsc(cm->id);
        if (dsc) {
            lv_image_set_src(img, dsc);
            lv_image_set_scale(img, 144 * 256 / THUMB_SIZE);
        } else {
            lv_color_t bg = lv_color_hsv_to_rgb(theme::hue_for_id(cm->id.c_str()), 45, 55);
            lv_obj_set_style_bg_color(img, bg, 0);
            lv_obj_set_style_bg_opa(img, LV_OPA_COVER, 0);
        }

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
        lv_obj_set_size(lbl, 188, 36);
        lv_obj_set_style_text_align(lbl, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_font(lbl, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(lbl, lv_color_hex(theme::kTextPrimary), 0);
        lv_obj_align(lbl, LV_ALIGN_BOTTOM_MID, 0, -2);

        lv_obj_add_event_cb(tile, [](lv_event_t *e) {
            size_t idx = (size_t)(intptr_t)lv_obj_get_user_data((lv_obj_t *)lv_event_get_target(e));
            if (idx < s_browseGridCardIds.size()) {
                std::string cid = s_browseGridCardIds[idx];
                std::string t = app_state_title_for_id(cid);
                dismissBrowseModal();
                ui_detail_open(cid, t);
            }
        }, LV_EVENT_CLICKED, nullptr);

        lv_obj_add_event_cb(tile, [](lv_event_t *e) {
            size_t idx = (size_t)(intptr_t)lv_obj_get_user_data((lv_obj_t *)lv_event_get_target(e));
            if (idx < s_browseGridCardIds.size()) {
                std::string cid = s_browseGridCardIds[idx];
                dismissBrowseModal();
                ui_play_card_now(cid);
            }
        }, LV_EVENT_LONG_PRESSED, nullptr);
    }
}

static void refreshLeftListHighlight() {
    if (!s_browseLeftList) return;
    uint32_t cnt = lv_obj_get_child_count(s_browseLeftList);
    for (uint32_t i = 0; i < cnt; i++) {
        lv_obj_t *row = lv_obj_get_child(s_browseLeftList, (int32_t)i);
        if (!row) continue;
        bool sel = ((int)i == s_browseSelectedIdx);
        lv_obj_set_style_bg_color(
            row, lv_color_hex(sel ? (!s_browseAuthorsTab ? theme::kAccentPurple : theme::kAccentBlue)
                                  : theme::kBgCard),
            0);
    }
}

static void populateBrowseList() {
    if (!s_browseLeftList) return;
    lv_obj_clean(s_browseLeftList);

    if (s_tabSeriesBtn && s_tabAuthorsBtn) {
        lv_obj_set_style_bg_color(
            s_tabSeriesBtn,
            lv_color_hex(!s_browseAuthorsTab ? theme::kAccentPurple : theme::kBgElevated), 0);
        lv_obj_set_style_bg_color(
            s_tabAuthorsBtn,
            lv_color_hex(s_browseAuthorsTab ? theme::kAccentBlue : theme::kBgElevated), 0);
    }

    auto addLeftRow = [&](size_t idx, const char *icon, const std::string &txt) {
        lv_obj_t *b = lv_button_create(s_browseLeftList);
        lv_obj_set_size(b, LV_PCT(100), 48);
        lv_obj_set_style_bg_color(b, lv_color_hex(theme::kBgCard), 0);
        lv_obj_set_style_radius(b, 12, 0);
        lv_obj_set_style_shadow_width(b, 0, 0);
        lv_obj_set_style_pad_hor(b, 14, 0);
        lv_obj_set_user_data(b, (void *)(intptr_t)idx);

        lv_obj_t *l = lv_label_create(b);
        std::string full = std::string(icon) + "  " + txt;
        lv_label_set_text(l, full.c_str());
        lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
        lv_obj_set_width(l, 286);
        lv_obj_set_style_text_font(l, &lv_font_montserrat_16, 0);
        lv_obj_set_style_text_color(l, lv_color_hex(theme::kTextPrimary), 0);
        lv_obj_align(l, LV_ALIGN_LEFT_MID, 0, 0);

        lv_obj_add_event_cb(b, [](lv_event_t *e) {
            s_browseSelectedIdx = (int)(intptr_t)lv_obj_get_user_data((lv_obj_t *)lv_event_get_target(e));
            refreshLeftListHighlight();
            populateBrowseRightPane();
        }, LV_EVENT_CLICKED, nullptr);
    };

    if (!s_browseAuthorsTab) {
        s_browseSeries = app_state_build_series(false);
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
            char rowTxt[128];
            snprintf(rowTxt, sizeof(rowTxt), "%s (%d)", s_browseSeries[i].name.c_str(), s_browseSeries[i].count);
            addLeftRow(i, LV_SYMBOL_LIST, rowTxt);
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
            char rowTxt[128];
            snprintf(rowTxt, sizeof(rowTxt), "%s (%d)", s_browseAuthors[i].name.c_str(), s_browseAuthors[i].count);
            addLeftRow(i, LV_SYMBOL_EDIT, rowTxt);
        }
    }

    refreshLeftListHighlight();
    populateBrowseRightPane();
}

void ui_modals_open_browse(bool startOnAuthors) {
    if (s_browseModal) return;
    s_browseAuthorsTab = startOnAuthors;
    s_browseSelectedIdx = 0;

    s_browseModal = lv_obj_create(lv_screen_active());
    lv_obj_set_size(s_browseModal, BOARD_LCD_H_RES, BOARD_LCD_V_RES);
    lv_obj_align(s_browseModal, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_set_style_bg_color(s_browseModal, lv_color_hex(theme::kBgCanvas), 0);
    lv_obj_set_style_bg_opa(s_browseModal, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_browseModal, 0, 0);
    lv_obj_set_style_radius(s_browseModal, 0, 0);
    lv_obj_set_style_pad_all(s_browseModal, 0, 0);
    lv_obj_set_scrollable(s_browseModal, false);
    lv_obj_set_gesture_bubble(s_browseModal, false);
    lv_obj_add_event_cb(s_browseModal, [](lv_event_t *) {
        lv_indev_t *indev = lv_indev_active();
        if (indev && lv_indev_get_gesture_dir(indev) == LV_DIR_RIGHT) {
            dismissBrowseModal();
        }
    }, LV_EVENT_GESTURE, nullptr);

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
            s_browseSelectedIdx = 0;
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

    // Left master rail (340 x 532)
    s_browseLeftList = lv_obj_create(s_browseModal);
    lv_obj_set_size(s_browseLeftList, 340, BOARD_LCD_V_RES - 68);
    lv_obj_align(s_browseLeftList, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_obj_set_style_bg_color(s_browseLeftList, lv_color_hex(theme::kBgBar), 0);
    lv_obj_set_style_border_width(s_browseLeftList, 0, 0);
    lv_obj_set_style_radius(s_browseLeftList, 0, 0);
    lv_obj_set_style_pad_all(s_browseLeftList, 12, 0);
    lv_obj_set_style_pad_row(s_browseLeftList, 8, 0);
    lv_obj_set_flex_flow(s_browseLeftList, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_gesture_bubble(s_browseLeftList, true);

    // Right visual pane (684 x 532)
    lv_obj_t *rightPane = lv_obj_create(s_browseModal);
    lv_obj_set_size(rightPane, BOARD_LCD_H_RES - 340, BOARD_LCD_V_RES - 68);
    lv_obj_align(rightPane, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    lv_obj_set_style_bg_color(rightPane, lv_color_hex(theme::kBgCanvas), 0);
    lv_obj_set_style_border_width(rightPane, 0, 0);
    lv_obj_set_style_radius(rightPane, 0, 0);
    lv_obj_set_style_pad_all(rightPane, 0, 0);
    lv_obj_set_scrollable(rightPane, false);
    lv_obj_set_gesture_bubble(rightPane, true);

    lv_obj_t *subHdr = lv_obj_create(rightPane);
    lv_obj_set_size(subHdr, BOARD_LCD_H_RES - 340, 56);
    lv_obj_align(subHdr, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_set_style_bg_opa(subHdr, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(subHdr, 0, 0);
    lv_obj_set_style_pad_hor(subHdr, 18, 0);
    lv_obj_set_scrollable(subHdr, false);

    s_browseRightTitle = lv_label_create(subHdr);
    lv_label_set_text(s_browseRightTitle, "");
    lv_label_set_long_mode(s_browseRightTitle, LV_LABEL_LONG_DOT);
    lv_obj_set_width(s_browseRightTitle, 470);
    lv_obj_set_style_text_font(s_browseRightTitle, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(s_browseRightTitle, lv_color_hex(theme::kTextPrimary), 0);
    lv_obj_align(s_browseRightTitle, LV_ALIGN_LEFT_MID, 0, 0);

    s_browseRightFilterBtn = lv_button_create(subHdr);
    lv_obj_set_size(s_browseRightFilterBtn, 136, 40);
    lv_obj_set_style_bg_color(s_browseRightFilterBtn, lv_color_hex(theme::kAccentBlue), 0);
    lv_obj_set_style_radius(s_browseRightFilterBtn, 12, 0);
    lv_obj_set_style_shadow_width(s_browseRightFilterBtn, 0, 0);
    lv_obj_align(s_browseRightFilterBtn, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_t *fbl = lv_label_create(s_browseRightFilterBtn);
    lv_label_set_text(fbl, "Filter Grid");
    lv_obj_set_style_text_font(fbl, &lv_font_montserrat_16, 0);
    lv_obj_center(fbl);
    lv_obj_add_event_cb(s_browseRightFilterBtn, [](lv_event_t *) {
        if (!s_browseAuthorsTab) {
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
        dismissBrowseModal();
        ui_grid_apply_view(0);
    }, LV_EVENT_CLICKED, nullptr);

    s_browseRightGrid = lv_obj_create(rightPane);
    lv_obj_set_size(s_browseRightGrid, BOARD_LCD_H_RES - 340, BOARD_LCD_V_RES - 68 - 56);
    lv_obj_align(s_browseRightGrid, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_bg_opa(s_browseRightGrid, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_browseRightGrid, 0, 0);
    lv_obj_set_style_pad_all(s_browseRightGrid, 16, 0);
    lv_obj_set_style_pad_column(s_browseRightGrid, 14, 0);
    lv_obj_set_style_pad_row(s_browseRightGrid, 14, 0);
    lv_obj_set_flex_flow(s_browseRightGrid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_gesture_bubble(s_browseRightGrid, true);

    populateBrowseList();
}

// =====================================================================
// 3. Developer & Settings Modal (5-tap hidden)
// =====================================================================

static lv_obj_t *s_devBackdrop = nullptr;
static lv_obj_t *s_devModal = nullptr;
static lv_obj_t *s_devLog = nullptr;
static lv_obj_t *s_devBlLbl = nullptr;
static lv_obj_t *s_devBlSlider = nullptr;

static void dismissDevModal() {
    if (s_devBackdrop) {
        lv_obj_delete_async(s_devBackdrop);
        s_devBackdrop = nullptr;
    }
    s_devModal = nullptr;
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
    addLine("Hardware: CrowPanel 9\" ESP32-P4 v%s (IDF %s)\n", YOTO_TOUCH_VERSION, esp_get_idf_version());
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

    s_devBackdrop = lv_obj_create(lv_screen_active());
    lv_obj_set_size(s_devBackdrop, BOARD_LCD_H_RES, BOARD_LCD_V_RES);
    lv_obj_align(s_devBackdrop, LV_ALIGN_CENTER, 0, 0);
    lv_obj_set_style_bg_color(s_devBackdrop, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_devBackdrop, LV_OPA_70, 0);
    lv_obj_set_style_border_width(s_devBackdrop, 0, 0);
    lv_obj_set_style_radius(s_devBackdrop, 0, 0);
    lv_obj_set_style_pad_all(s_devBackdrop, 0, 0);
    lv_obj_set_scrollable(s_devBackdrop, false);
    lv_obj_set_clickable(s_devBackdrop, true);
    lv_obj_set_gesture_bubble(s_devBackdrop, false);
    lv_obj_add_event_cb(s_devBackdrop, [](lv_event_t *e) {
        if (lv_event_get_target(e) == lv_event_get_current_target(e)) {
            dismissDevModal();
        }
    }, LV_EVENT_CLICKED, nullptr);

    s_devModal = lv_obj_create(s_devBackdrop);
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
