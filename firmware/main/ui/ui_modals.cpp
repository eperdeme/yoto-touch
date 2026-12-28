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
#include "net/ota_update.h"
#include "net/yoto_api.h"
#include "storage/sd_cache.h"

// =====================================================================
// 1. Artwork-Driven Now Playing Stage
// =====================================================================

static lv_obj_t *s_npBackdrop = nullptr;
static lv_obj_t *s_npModal = nullptr;
static lv_obj_t *s_npCoverWrap = nullptr;
static lv_obj_t *s_npCoverImg = nullptr;
static lv_obj_t *s_npCoverFallback = nullptr;
static lv_obj_t *s_npChaptersBtn = nullptr;
static lv_obj_t *s_npKickerLbl = nullptr;
static lv_obj_t *s_npTitleLbl = nullptr;
static lv_obj_t *s_npSubLbl = nullptr;
static lv_obj_t *s_npVolLbl = nullptr;
static lv_obj_t *s_npVolSlider = nullptr;
static lv_obj_t *s_npPlayPauseBtn = nullptr;
static lv_obj_t *s_npPlayPauseLbl = nullptr;
static lv_obj_t *s_npChapterRow = nullptr;
static lv_obj_t *s_npChPrevBtn = nullptr;
static lv_obj_t *s_npChNextBtn = nullptr;
static lv_obj_t *s_npChLbl = nullptr;
static lv_obj_t *s_npDevRow = nullptr;
static std::vector<YotoDevice> s_cachedDevices;
static std::vector<YotoChapter> s_npChapters;
static std::string s_npChaptersCardId;

static void dismissNpModal() {
    if (s_npBackdrop) {
        lv_obj_delete_async(s_npBackdrop);
        s_npBackdrop = nullptr;
    }
    s_npModal = nullptr;
    s_npCoverWrap = nullptr;
    s_npCoverImg = nullptr;
    s_npCoverFallback = nullptr;
    s_npChaptersBtn = nullptr;
    s_npKickerLbl = nullptr;
    s_npTitleLbl = nullptr;
    s_npSubLbl = nullptr;
    s_npVolLbl = nullptr;
    s_npVolSlider = nullptr;
    s_npPlayPauseBtn = nullptr;
    s_npPlayPauseLbl = nullptr;
    s_npChapterRow = nullptr;
    s_npChPrevBtn = nullptr;
    s_npChNextBtn = nullptr;
    s_npChLbl = nullptr;
    s_npDevRow = nullptr;
    s_npChapters.clear();
    s_npChaptersCardId.clear();
}

void ui_modals_detach_cover_dsc(const lv_image_dsc_t *dsc) {
    if (!dsc) return;
    if (s_npCoverImg && lv_image_get_src(s_npCoverImg) == dsc) {
        lv_image_set_src(s_npCoverImg, nullptr);
    }
}

static void updateNpCardDetails();

void ui_modals_on_covers_ready() {
    if (s_npModal && !g_app.nowPlayingId.empty() && s_npCoverImg &&
        lv_image_get_src(s_npCoverImg) == nullptr && cover_cache_has(g_app.nowPlayingId)) {
        updateNpCardDetails();
    }
}

static int currentNpChapterIndex() {
    if (s_npChapters.empty()) return 0;
    if (!g_app.nowPlayingChapterKey.empty()) {
        for (int i = 0; i < (int)s_npChapters.size(); i++) {
            if (s_npChapters[i].key == g_app.nowPlayingChapterKey) return i;
        }
    }
    return 0;
}

static void updateNpChapterBar() {
    if (!s_npChapterRow) return;
    if (g_app.nowPlayingId.empty()) {
        s_npChapters.clear();
        s_npChaptersCardId.clear();
        lv_obj_set_hidden(s_npChapterRow, true);
        return;
    }
    if (s_npChaptersCardId != g_app.nowPlayingId) {
        s_npChaptersCardId = g_app.nowPlayingId;
        yotoParseCachedCardChapters(g_app.nowPlayingId, s_npChapters);
    }
    if (s_npChapters.size() <= 1) {
        lv_obj_set_hidden(s_npChapterRow, true);
        return;
    }
    lv_obj_set_hidden(s_npChapterRow, false);
    int idx = currentNpChapterIndex();
    bool hasPrev = idx > 0;
    bool hasNext = idx + 1 < (int)s_npChapters.size();
    if (s_npChPrevBtn) {
        lv_obj_set_clickable(s_npChPrevBtn, hasPrev);
        lv_obj_set_style_opa(s_npChPrevBtn, hasPrev ? LV_OPA_COVER : LV_OPA_40, 0);
    }
    if (s_npChNextBtn) {
        lv_obj_set_clickable(s_npChNextBtn, hasNext);
        lv_obj_set_style_opa(s_npChNextBtn, hasNext ? LV_OPA_COVER : LV_OPA_40, 0);
    }
    if (s_npChLbl) {
        lv_label_set_text_fmt(s_npChLbl, "Ch %d/%u: %s",
                              idx + 1, (unsigned)s_npChapters.size(),
                              s_npChapters[idx].title.c_str());
    }
}

static void updateNpCardDetails() {
    if (!s_npModal) return;
    const auto &p = theme::current();
    bool hasCard = !g_app.nowPlayingId.empty();
    const CardMeta *card = hasCard ? app_state_find_card(g_app.nowPlayingId) : nullptr;

    lv_color_t accent = lv_color_hex(p.borderMuted);
    lv_color_t bgTop  = lv_color_hex(p.bgBar);
    if (hasCard) {
        theme::accent_for_card(
            g_app.nowPlayingId.c_str(),
            cover_cache_get_accent(g_app.nowPlayingId),
            accent, bgTop);
    }
    lv_obj_set_style_bg_color(s_npModal, bgTop, 0);
    if (s_npCoverWrap) {
        lv_obj_set_style_border_color(
            s_npCoverWrap,
            hasCard ? accent : lv_color_hex(p.borderMuted), 0);
    }

    const lv_image_dsc_t *dsc = hasCard ? cover_cache_get_dsc(g_app.nowPlayingId) : nullptr;
    if (s_npCoverImg) {
        lv_image_set_src(s_npCoverImg, dsc);
        lv_obj_set_hidden(s_npCoverImg, dsc == nullptr);
    }
    if (s_npCoverFallback) {
        lv_obj_set_hidden(s_npCoverFallback, dsc != nullptr);
    }
    if (s_npChaptersBtn) {
        lv_obj_set_hidden(s_npChaptersBtn, !hasCard);
    }

    if (s_npKickerLbl) {
        lv_label_set_text(s_npKickerLbl, hasCard ? "NOW PLAYING" : "PLAYER CONTROLS");
        lv_obj_set_style_text_color(
            s_npKickerLbl,
            lv_color_hex(hasCard ? p.accentPlay : p.textMuted), 0);
    }

    if (s_npTitleLbl) {
        std::string title = !g_app.nowPlayingTitle.empty()
                                ? g_app.nowPlayingTitle
                                : (card ? card->title : "");
        lv_label_set_text(s_npTitleLbl, title.empty() ? "No Card Playing" : title.c_str());
    }

    if (s_npSubLbl) {
        std::string dev = yotoGetDeviceName();
        if (dev.empty()) dev = "Yoto Player";
        std::string sub;
        if (card && !card->author.empty()) {
            sub = "by " + card->author + "  " LV_SYMBOL_BULLET "  " + dev;
        } else {
            sub = dev;
        }
        if (!board_wifi_connected()) sub += " (Offline)";
        else if (!g_app.deviceOnline) sub += " (Standby)";
        lv_label_set_text(s_npSubLbl, sub.c_str());
    }
    updateNpChapterBar();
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
    const auto &p = theme::current();
    if (g_app.isPlaying) {
        lv_label_set_text(s_npPlayPauseLbl, LV_SYMBOL_PAUSE "  Pause");
        lv_obj_set_style_bg_color(s_npPlayPauseBtn, lv_color_hex(p.bgElevated), 0);
        lv_obj_set_style_text_color(s_npPlayPauseLbl, lv_color_hex(p.textPrimary), 0);
    } else {
        lv_label_set_text(s_npPlayPauseLbl, LV_SYMBOL_PLAY "  Resume");
        lv_obj_set_style_bg_color(s_npPlayPauseBtn, lv_color_hex(p.accentPlay), 0);
        lv_obj_set_style_text_color(s_npPlayPauseLbl, lv_color_white(), 0);
    }
}

static void rebuildDevicePills() {
    if (!s_npDevRow) return;
    const auto &p = theme::current();
    lv_obj_clean(s_npDevRow);

    std::string activeId = yotoGetDeviceId();
    if (s_cachedDevices.empty()) {
        lv_obj_t *lbl = lv_label_create(s_npDevRow);
        std::string name = yotoGetDeviceName();
        lv_label_set_text(lbl, name.empty() ? "No players found" : name.c_str());
        lv_obj_set_style_text_font(lbl, &lv_font_montserrat_16, 0);
        lv_obj_set_style_text_color(lbl, lv_color_hex(p.textMuted), 0);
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
            b, lv_color_hex(selected ? p.accentPrimary : p.bgElevated), 0);
        lv_obj_set_user_data(b, (void *)(intptr_t)i);

        lv_obj_t *l = lv_label_create(b);
        std::string txt = d.name + (d.online ? "  " LV_SYMBOL_OK : "  (off)");
        lv_label_set_text(l, txt.c_str());
        lv_obj_set_style_text_font(l, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(
            l, selected ? lv_color_white() : lv_color_hex(p.textPrimary), 0);
        lv_obj_center(l);

        lv_obj_add_event_cb(b, [](lv_event_t *e) {
            size_t idx = (size_t)(intptr_t)lv_obj_get_user_data((lv_obj_t *)lv_event_get_target(e));
            if (idx < s_cachedDevices.size()) {
                yotoSelectDeviceInMemory(s_cachedDevices[idx].deviceId, s_cachedDevices[idx].name);
                rebuildDevicePills();
                updateNpCardDetails();
                ui_grid_update_now_playing();
                net_set_device(s_cachedDevices[idx].deviceId, s_cachedDevices[idx].name);
            }
        }, LV_EVENT_CLICKED, nullptr);
    }
}

void ui_modals_on_devices(const std::vector<YotoDevice> &devs) {
    s_cachedDevices = devs;
    rebuildDevicePills();
}

void ui_modals_on_device_state(const YotoDeviceState &) {
    updateNpCardDetails();
    updateNpVolumeWidgets();
    updateNpPlayPauseBtn();
}

void ui_modals_open_player() {
    if (s_npModal) return;
    const auto &p = theme::current();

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
    lv_obj_set_size(s_npModal, 880, 500);
    lv_obj_center(s_npModal);
    lv_obj_set_style_bg_color(s_npModal, lv_color_hex(p.bgBar), 0);
    lv_obj_set_style_bg_opa(s_npModal, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(s_npModal, lv_color_hex(p.borderMuted), 0);
    lv_obj_set_style_border_width(s_npModal, 1, 0);
    lv_obj_set_style_radius(s_npModal, 24, 0);
    lv_obj_set_style_pad_all(s_npModal, 28, 0);
    lv_obj_set_scrollable(s_npModal, false);

    // Left: 256x256 cover frame + View Chapters shortcut
    s_npCoverWrap = lv_obj_create(s_npModal);
    lv_obj_set_size(s_npCoverWrap, 256, 256);
    lv_obj_set_pos(s_npCoverWrap, 0, 52);
    lv_obj_set_style_bg_color(s_npCoverWrap, lv_color_hex(p.bgCard), 0);
    lv_obj_set_style_bg_opa(s_npCoverWrap, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_npCoverWrap, 2, 0);
    lv_obj_set_style_border_color(s_npCoverWrap, lv_color_hex(p.borderMuted), 0);
    lv_obj_set_style_radius(s_npCoverWrap, 18, 0);
    lv_obj_set_style_pad_all(s_npCoverWrap, 0, 0);
    lv_obj_set_scrollable(s_npCoverWrap, false);

    s_npCoverImg = lv_image_create(s_npCoverWrap);
    lv_obj_set_size(s_npCoverImg, 240, 240);
    lv_image_set_scale(s_npCoverImg, 240 * 256 / THUMB_SIZE);
    lv_obj_set_style_radius(s_npCoverImg, 12, 0);
    lv_obj_set_style_clip_corner(s_npCoverImg, true, 0);
    lv_obj_center(s_npCoverImg);

    s_npCoverFallback = lv_label_create(s_npCoverWrap);
    lv_label_set_text(s_npCoverFallback, LV_SYMBOL_AUDIO);
    lv_obj_set_style_text_font(s_npCoverFallback, &lv_font_montserrat_48, 0);
    lv_obj_set_style_text_color(s_npCoverFallback, lv_color_hex(p.textDim), 0);
    lv_obj_center(s_npCoverFallback);

    s_npChaptersBtn = lv_button_create(s_npModal);
    lv_obj_set_size(s_npChaptersBtn, 256, 44);
    lv_obj_set_pos(s_npChaptersBtn, 0, 324);
    lv_obj_set_style_bg_color(s_npChaptersBtn, lv_color_hex(p.bgElevated), 0);
    lv_obj_set_style_radius(s_npChaptersBtn, 22, 0);
    lv_obj_set_style_border_width(s_npChaptersBtn, 1, 0);
    lv_obj_set_style_border_color(s_npChaptersBtn, lv_color_hex(p.borderMuted), 0);
    lv_obj_set_style_shadow_width(s_npChaptersBtn, 0, 0);
    lv_obj_add_event_cb(s_npChaptersBtn, [](lv_event_t *) {
        std::string cid = g_app.nowPlayingId;
        std::string title = g_app.nowPlayingTitle;
        dismissNpModal();
        if (!cid.empty()) {
            ui_detail_open(cid, title);
        }
    }, LV_EVENT_CLICKED, nullptr);
    lv_obj_t *chl = lv_label_create(s_npChaptersBtn);
    lv_label_set_text(chl, LV_SYMBOL_LIST "  View Chapters");
    lv_obj_set_style_text_font(chl, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(chl, lv_color_hex(p.textPrimary), 0);
    lv_obj_center(chl);

    // Right column (x = 284, w = 540)
    s_npKickerLbl = lv_label_create(s_npModal);
    lv_label_set_text(s_npKickerLbl, "NOW PLAYING");
    lv_obj_set_style_text_font(s_npKickerLbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(s_npKickerLbl, lv_color_hex(p.accentPlay), 0);
    lv_obj_set_pos(s_npKickerLbl, 284, 4);

    lv_obj_t *closeBtn = lv_button_create(s_npModal);
    lv_obj_set_size(closeBtn, 92, 42);
    lv_obj_align(closeBtn, LV_ALIGN_TOP_RIGHT, 0, 0);
    lv_obj_set_style_bg_color(closeBtn, lv_color_hex(p.bgElevated), 0);
    lv_obj_set_style_radius(closeBtn, 21, 0);
    lv_obj_set_style_shadow_width(closeBtn, 0, 0);
    lv_obj_add_event_cb(closeBtn, [](lv_event_t *) { dismissNpModal(); }, LV_EVENT_CLICKED, nullptr);
    lv_obj_t *cl = lv_label_create(closeBtn);
    lv_label_set_text(cl, "Done");
    lv_obj_set_style_text_font(cl, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(cl, lv_color_hex(p.textPrimary), 0);
    lv_obj_center(cl);

    s_npTitleLbl = lv_label_create(s_npModal);
    lv_label_set_text(s_npTitleLbl, "No Card Playing");
    lv_label_set_long_mode(s_npTitleLbl, LV_LABEL_LONG_DOT);
    lv_obj_set_width(s_npTitleLbl, 436);
    lv_obj_set_style_text_font(s_npTitleLbl, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(s_npTitleLbl, lv_color_hex(p.textPrimary), 0);
    lv_obj_set_pos(s_npTitleLbl, 284, 30);

    s_npSubLbl = lv_label_create(s_npModal);
    lv_label_set_text(s_npSubLbl, "Yoto Player");
    lv_label_set_long_mode(s_npSubLbl, LV_LABEL_LONG_DOT);
    lv_obj_set_width(s_npSubLbl, 540);
    lv_obj_set_style_text_font(s_npSubLbl, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(s_npSubLbl, lv_color_hex(p.textMuted), 0);
    lv_obj_set_pos(s_npSubLbl, 284, 72);

    // Transport buttons (y = 120, y_abs = 198..262)
    s_npPlayPauseBtn = lv_button_create(s_npModal);
    lv_obj_set_size(s_npPlayPauseBtn, 260, 64);
    lv_obj_set_pos(s_npPlayPauseBtn, 284, 120);
    lv_obj_set_style_radius(s_npPlayPauseBtn, 32, 0);
    lv_obj_set_style_shadow_width(s_npPlayPauseBtn, 0, 0);
    s_npPlayPauseLbl = lv_label_create(s_npPlayPauseBtn);
    lv_obj_set_style_text_font(s_npPlayPauseLbl, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(s_npPlayPauseLbl, lv_color_hex(p.textPrimary), 0);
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
    lv_obj_set_size(stopBtn, 260, 64);
    lv_obj_set_pos(stopBtn, 564, 120);
    lv_obj_set_style_bg_color(stopBtn, lv_color_hex(theme::kAccentRed), 0);
    lv_obj_set_style_radius(stopBtn, 32, 0);
    lv_obj_set_style_shadow_width(stopBtn, 0, 0);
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

    // Volume section (y = 212)
    lv_obj_t *vHdr = lv_label_create(s_npModal);
    lv_label_set_text(vHdr, "Volume");
    lv_obj_set_style_text_color(vHdr, lv_color_hex(p.textMuted), 0);
    lv_obj_set_style_text_font(vHdr, &lv_font_montserrat_18, 0);
    lv_obj_set_pos(vHdr, 284, 212);

    s_npVolLbl = lv_label_create(s_npModal);
    lv_obj_set_style_text_color(s_npVolLbl, lv_color_hex(p.textPrimary), 0);
    lv_obj_set_style_text_font(s_npVolLbl, &lv_font_montserrat_20, 0);
    lv_obj_align(s_npVolLbl, LV_ALIGN_TOP_RIGHT, 0, 210);

    lv_obj_t *minBtn = lv_button_create(s_npModal);
    lv_obj_set_size(minBtn, 60, 52);
    lv_obj_set_pos(minBtn, 284, 246);
    lv_obj_set_style_bg_color(minBtn, lv_color_hex(p.bgElevated), 0);
    lv_obj_set_style_radius(minBtn, 26, 0);
    lv_obj_set_style_shadow_width(minBtn, 0, 0);
    lv_obj_t *ml = lv_label_create(minBtn);
    lv_label_set_text(ml, LV_SYMBOL_MINUS);
    lv_obj_set_style_text_font(ml, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(ml, lv_color_hex(p.textPrimary), 0);
    lv_obj_center(ml);
    lv_obj_add_event_cb(minBtn, [](lv_event_t *) {
        ui_note_local_playback_action();
        g_app.volume = std::max(0, std::min(g_app.maxVolumeLimit, g_app.volume - 10));
        updateNpVolumeWidgets();
        net_set_volume(g_app.volume);
    }, LV_EVENT_CLICKED, nullptr);

    s_npVolSlider = lv_slider_create(s_npModal);
    lv_obj_set_size(s_npVolSlider, 396, 22);
    lv_obj_set_pos(s_npVolSlider, 356, 261);
    lv_obj_set_style_bg_color(s_npVolSlider, lv_color_hex(p.bgElevated), LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_npVolSlider, lv_color_hex(p.accentPrimary), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s_npVolSlider, p.isLight ? lv_color_hex(p.accentPrimary) : lv_color_white(), LV_PART_KNOB);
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
    lv_obj_set_size(plsBtn, 60, 52);
    lv_obj_set_pos(plsBtn, 764, 246);
    lv_obj_set_style_bg_color(plsBtn, lv_color_hex(p.bgElevated), 0);
    lv_obj_set_style_radius(plsBtn, 26, 0);
    lv_obj_set_style_shadow_width(plsBtn, 0, 0);
    lv_obj_t *pl = lv_label_create(plsBtn);
    lv_label_set_text(pl, LV_SYMBOL_PLUS);
    lv_obj_set_style_text_font(pl, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(pl, lv_color_hex(p.textPrimary), 0);
    lv_obj_center(pl);
    lv_obj_add_event_cb(plsBtn, [](lv_event_t *) {
        ui_note_local_playback_action();
        g_app.volume = std::max(0, std::min(g_app.maxVolumeLimit, g_app.volume + 10));
        updateNpVolumeWidgets();
        net_set_volume(g_app.volume);
    }, LV_EVENT_CLICKED, nullptr);

    // Chapter skip row (y = 322, between volume and player selector)
    s_npChapterRow = lv_obj_create(s_npModal);
    lv_obj_set_size(s_npChapterRow, 540, 48);
    lv_obj_set_pos(s_npChapterRow, 284, 322);
    lv_obj_set_style_bg_color(s_npChapterRow, lv_color_hex(p.bgCard), 0);
    lv_obj_set_style_bg_opa(s_npChapterRow, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_npChapterRow, 1, 0);
    lv_obj_set_style_border_color(s_npChapterRow, lv_color_hex(p.borderMuted), 0);
    lv_obj_set_style_radius(s_npChapterRow, 24, 0);
    lv_obj_set_style_pad_all(s_npChapterRow, 2, 0);
    lv_obj_set_scrollable(s_npChapterRow, false);
    lv_obj_set_hidden(s_npChapterRow, true);

    s_npChPrevBtn = lv_button_create(s_npChapterRow);
    lv_obj_set_size(s_npChPrevBtn, 56, 42);
    lv_obj_align(s_npChPrevBtn, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_set_style_bg_color(s_npChPrevBtn, lv_color_hex(p.bgElevated), 0);
    lv_obj_set_style_radius(s_npChPrevBtn, 21, 0);
    lv_obj_set_style_shadow_width(s_npChPrevBtn, 0, 0);
    lv_obj_t *cpl = lv_label_create(s_npChPrevBtn);
    lv_label_set_text(cpl, LV_SYMBOL_PREV);
    lv_obj_set_style_text_font(cpl, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(cpl, lv_color_hex(p.textPrimary), 0);
    lv_obj_center(cpl);
    lv_obj_add_event_cb(s_npChPrevBtn, [](lv_event_t *) {
        if (s_npChapters.size() <= 1 || g_app.nowPlayingId.empty()) return;
        int idx = currentNpChapterIndex();
        if (idx <= 0) return;
        idx--;
        ui_play_card_now(g_app.nowPlayingId, s_npChapters[idx].key);
        updateNpChapterBar();
    }, LV_EVENT_CLICKED, nullptr);

    s_npChLbl = lv_label_create(s_npChapterRow);
    lv_label_set_text(s_npChLbl, "");
    lv_label_set_long_mode(s_npChLbl, LV_LABEL_LONG_DOT);
    lv_obj_set_width(s_npChLbl, 404);
    lv_obj_set_style_text_align(s_npChLbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(s_npChLbl, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_npChLbl, lv_color_hex(p.textPrimary), 0);
    lv_obj_center(s_npChLbl);

    s_npChNextBtn = lv_button_create(s_npChapterRow);
    lv_obj_set_size(s_npChNextBtn, 56, 42);
    lv_obj_align(s_npChNextBtn, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_set_style_bg_color(s_npChNextBtn, lv_color_hex(p.bgElevated), 0);
    lv_obj_set_style_radius(s_npChNextBtn, 21, 0);
    lv_obj_set_style_shadow_width(s_npChNextBtn, 0, 0);
    lv_obj_t *cnl = lv_label_create(s_npChNextBtn);
    lv_label_set_text(cnl, LV_SYMBOL_NEXT);
    lv_obj_set_style_text_font(cnl, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(cnl, lv_color_hex(p.textPrimary), 0);
    lv_obj_center(cnl);
    lv_obj_add_event_cb(s_npChNextBtn, [](lv_event_t *) {
        if (s_npChapters.size() <= 1 || g_app.nowPlayingId.empty()) return;
        int idx = currentNpChapterIndex();
        if (idx + 1 >= (int)s_npChapters.size()) return;
        idx++;
        ui_play_card_now(g_app.nowPlayingId, s_npChapters[idx].key);
        updateNpChapterBar();
    }, LV_EVENT_CLICKED, nullptr);

    // Player selector row (y = 392)
    s_npDevRow = lv_obj_create(s_npModal);
    lv_obj_set_size(s_npDevRow, 540, 48);
    lv_obj_set_pos(s_npDevRow, 284, 392);
    lv_obj_set_style_bg_opa(s_npDevRow, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_npDevRow, 0, 0);
    lv_obj_set_style_pad_all(s_npDevRow, 0, 0);
    lv_obj_set_style_pad_column(s_npDevRow, 10, 0);
    lv_obj_set_flex_flow(s_npDevRow, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_npDevRow, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    updateNpCardDetails();
    updateNpVolumeWidgets();
    rebuildDevicePills();
    net_fetch_devices();
}

// =====================================================================
// 2. Browse Tab Delegate (inline in Material 3 Rail)
// =====================================================================

void ui_modals_open_browse(bool startOnAuthors) {
    ui_grid_show_tab(startOnAuthors ? 3 : 2);
}

// =====================================================================
// 3. Kid-Safe Settings Modal (Themes, Brightness, Refresh Library)
// =====================================================================

static lv_obj_t *s_setBackdrop = nullptr;
static lv_obj_t *s_setModal = nullptr;
static lv_obj_t *s_setTitle = nullptr;
static lv_obj_t *s_setDoneBtn = nullptr;
static lv_obj_t *s_setDoneLbl = nullptr;
static lv_obj_t *s_setThemeHdr = nullptr;
static lv_obj_t *s_setThemeCards[theme::kThemeCount] = {};
static lv_obj_t *s_setThemeChecks[theme::kThemeCount] = {};
static lv_obj_t *s_setBlHdr = nullptr;
static lv_obj_t *s_setBlLbl = nullptr;
static lv_obj_t *s_setBlSlider = nullptr;
static lv_obj_t *s_setBedtimeBtn = nullptr;
static lv_obj_t *s_setBedtimeLbl = nullptr;
static lv_obj_t *s_setBedtimeSchedBtn = nullptr;
static lv_obj_t *s_setBedtimeSchedLbl = nullptr;
static lv_obj_t *s_setRefreshBtn = nullptr;
static lv_obj_t *s_setPlayerBtn = nullptr;
static lv_obj_t *s_setPlayerLbl = nullptr;

static void dismissSettingsModal() {
    if (s_setBackdrop) {
        lv_obj_delete_async(s_setBackdrop);
        s_setBackdrop = nullptr;
    }
    s_setModal = nullptr;
    s_setTitle = nullptr;
    s_setDoneBtn = nullptr;
    s_setDoneLbl = nullptr;
    s_setThemeHdr = nullptr;
    for (int i = 0; i < theme::kThemeCount; i++) {
        s_setThemeCards[i] = nullptr;
        s_setThemeChecks[i] = nullptr;
    }
    s_setBlHdr = nullptr;
    s_setBlLbl = nullptr;
    s_setBlSlider = nullptr;
    s_setBedtimeBtn = nullptr;
    s_setBedtimeLbl = nullptr;
    s_setBedtimeSchedBtn = nullptr;
    s_setBedtimeSchedLbl = nullptr;
    s_setRefreshBtn = nullptr;
    s_setPlayerBtn = nullptr;
    s_setPlayerLbl = nullptr;
}

static void refreshSettingsBedtimeWidgets() {
    const auto &p = theme::current();
    if (s_setBedtimeBtn && s_setBedtimeLbl) {
        lv_label_set_text(s_setBedtimeLbl,
                          g_app.bedtimeAutoEnabled ? "Auto Bedtime: ON" : "Auto Bedtime: OFF");
        lv_obj_set_style_bg_color(
            s_setBedtimeBtn,
            lv_color_hex(g_app.bedtimeAutoEnabled ? theme::kAccentAmber : p.bgElevated), 0);
        lv_obj_set_style_border_color(
            s_setBedtimeBtn,
            lv_color_hex(g_app.bedtimeAutoEnabled ? theme::kAccentAmber : p.borderMuted), 0);
        lv_obj_set_style_text_color(
            s_setBedtimeLbl,
            g_app.bedtimeAutoEnabled ? lv_color_white() : lv_color_hex(p.textPrimary), 0);
    }
    if (s_setBedtimeSchedBtn && s_setBedtimeSchedLbl) {
        lv_label_set_text_fmt(s_setBedtimeSchedLbl, "Window: %02u:00 - %02u:00",
                              (unsigned)g_app.bedtimeStartHour,
                              (unsigned)g_app.bedtimeEndHour);
        lv_obj_set_style_bg_color(s_setBedtimeSchedBtn, lv_color_hex(p.bgElevated), 0);
        lv_obj_set_style_border_color(s_setBedtimeSchedBtn, lv_color_hex(p.borderMuted), 0);
        lv_obj_set_style_text_color(s_setBedtimeSchedLbl, lv_color_hex(p.textPrimary), 0);
    }
}

static void refreshSettingsModalTheme() {
    if (!s_setModal) return;
    const auto &p = theme::current();
    int cur = theme::current_id();

    lv_obj_set_style_bg_color(s_setModal, lv_color_hex(p.bgBar), 0);
    lv_obj_set_style_border_color(s_setModal, lv_color_hex(p.borderMuted), 0);
    if (s_setTitle)    lv_obj_set_style_text_color(s_setTitle, lv_color_hex(p.textPrimary), 0);
    if (s_setDoneBtn)  lv_obj_set_style_bg_color(s_setDoneBtn, lv_color_hex(p.bgElevated), 0);
    if (s_setDoneLbl)  lv_obj_set_style_text_color(s_setDoneLbl, lv_color_hex(p.textPrimary), 0);
    if (s_setThemeHdr) lv_obj_set_style_text_color(s_setThemeHdr, lv_color_hex(p.textMuted), 0);
    if (s_setBlHdr)    lv_obj_set_style_text_color(s_setBlHdr, lv_color_hex(p.textPrimary), 0);
    if (s_setBlLbl)    lv_obj_set_style_text_color(s_setBlLbl, lv_color_hex(p.accentPrimary), 0);
    if (s_setBlSlider) {
        lv_obj_set_style_bg_color(s_setBlSlider, lv_color_hex(p.bgElevated), LV_PART_MAIN);
        lv_obj_set_style_bg_color(s_setBlSlider, lv_color_hex(p.accentPrimary), LV_PART_INDICATOR);
        lv_obj_set_style_bg_color(
            s_setBlSlider,
            p.isLight ? lv_color_hex(p.accentPrimary) : lv_color_white(), LV_PART_KNOB);
    }
    if (s_setRefreshBtn) lv_obj_set_style_bg_color(s_setRefreshBtn, lv_color_hex(p.accentPrimary), 0);
    if (s_setPlayerBtn) {
        lv_obj_set_style_bg_color(s_setPlayerBtn, lv_color_hex(p.bgElevated), 0);
        lv_obj_set_style_border_color(s_setPlayerBtn, lv_color_hex(p.borderMuted), 0);
    }
    if (s_setPlayerLbl) lv_obj_set_style_text_color(s_setPlayerLbl, lv_color_hex(p.textPrimary), 0);
    refreshSettingsBedtimeWidgets();

    for (int i = 0; i < theme::kThemeCount; i++) {
        const auto &pal = theme::palette(i);
        bool active = (i == cur);
        if (s_setThemeCards[i]) {
            lv_obj_set_style_border_color(
                s_setThemeCards[i],
                lv_color_hex(active ? pal.accentPrimary : pal.borderMuted), 0);
            lv_obj_set_style_border_width(s_setThemeCards[i], active ? 2 : 1, 0);
        }
        if (s_setThemeChecks[i]) {
            lv_obj_set_hidden(s_setThemeChecks[i], !active);
        }
    }
}

void ui_modals_open_settings() {
    if (s_setModal) return;
    const auto &p = theme::current();

    s_setBackdrop = lv_obj_create(lv_screen_active());
    lv_obj_set_size(s_setBackdrop, BOARD_LCD_H_RES, BOARD_LCD_V_RES);
    lv_obj_align(s_setBackdrop, LV_ALIGN_CENTER, 0, 0);
    lv_obj_set_style_bg_color(s_setBackdrop, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_setBackdrop, LV_OPA_70, 0);
    lv_obj_set_style_border_width(s_setBackdrop, 0, 0);
    lv_obj_set_style_radius(s_setBackdrop, 0, 0);
    lv_obj_set_style_pad_all(s_setBackdrop, 0, 0);
    lv_obj_set_scrollable(s_setBackdrop, false);
    lv_obj_set_clickable(s_setBackdrop, true);
    lv_obj_set_gesture_bubble(s_setBackdrop, false);
    lv_obj_add_event_cb(s_setBackdrop, [](lv_event_t *e) {
        if (lv_event_get_target(e) == lv_event_get_current_target(e)) {
            dismissSettingsModal();
        }
    }, LV_EVENT_CLICKED, nullptr);

    s_setModal = lv_obj_create(s_setBackdrop);
    lv_obj_set_size(s_setModal, 760, 496);
    lv_obj_center(s_setModal);
    lv_obj_set_style_bg_color(s_setModal, lv_color_hex(p.bgBar), 0);
    lv_obj_set_style_bg_opa(s_setModal, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(s_setModal, lv_color_hex(p.borderMuted), 0);
    lv_obj_set_style_border_width(s_setModal, 1, 0);
    lv_obj_set_style_radius(s_setModal, 24, 0);
    lv_obj_set_style_pad_all(s_setModal, 28, 0);
    lv_obj_set_scrollable(s_setModal, false);

    s_setTitle = lv_label_create(s_setModal);
    lv_label_set_text(s_setTitle, LV_SYMBOL_SETTINGS "  Settings");
    lv_obj_set_style_text_font(s_setTitle, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(s_setTitle, lv_color_hex(p.textPrimary), 0);
    lv_obj_set_pos(s_setTitle, 0, 2);

    s_setDoneBtn = lv_button_create(s_setModal);
    lv_obj_set_size(s_setDoneBtn, 92, 42);
    lv_obj_align(s_setDoneBtn, LV_ALIGN_TOP_RIGHT, 0, 0);
    lv_obj_set_style_bg_color(s_setDoneBtn, lv_color_hex(p.bgElevated), 0);
    lv_obj_set_style_radius(s_setDoneBtn, 21, 0);
    lv_obj_set_style_shadow_width(s_setDoneBtn, 0, 0);
    lv_obj_add_event_cb(s_setDoneBtn, [](lv_event_t *) { dismissSettingsModal(); }, LV_EVENT_CLICKED, nullptr);
    s_setDoneLbl = lv_label_create(s_setDoneBtn);
    lv_label_set_text(s_setDoneLbl, "Done");
    lv_obj_set_style_text_font(s_setDoneLbl, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(s_setDoneLbl, lv_color_hex(p.textPrimary), 0);
    lv_obj_center(s_setDoneLbl);

    s_setThemeHdr = lv_label_create(s_setModal);
    lv_label_set_text(s_setThemeHdr, "Theme");
    lv_obj_set_style_text_font(s_setThemeHdr, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(s_setThemeHdr, lv_color_hex(p.textMuted), 0);
    lv_obj_set_pos(s_setThemeHdr, 0, 56);

    for (int i = 0; i < theme::kThemeCount; i++) {
        const auto &pal = theme::palette(i);
        int col = i % 3;
        int row = i / 3;

        lv_obj_t *card = lv_button_create(s_setModal);
        lv_obj_set_size(card, 224, 74);
        lv_obj_set_pos(card, col * 240, 88 + row * 88);
        lv_obj_set_style_bg_color(card, lv_color_hex(pal.bgCanvas), 0);
        lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(card, 16, 0);
        lv_obj_set_style_shadow_width(card, 0, 0);
        lv_obj_set_style_pad_all(card, 0, 0);
        lv_obj_set_user_data(card, (void *)(intptr_t)i);

        auto mkSwatch = [&](int x, uint32_t colHex) {
            lv_obj_t *sw = lv_obj_create(card);
            lv_obj_set_size(sw, 18, 18);
            lv_obj_set_pos(sw, x, 28);
            lv_obj_set_style_radius(sw, 9, 0);
            lv_obj_set_style_bg_color(sw, lv_color_hex(colHex), 0);
            lv_obj_set_style_bg_opa(sw, LV_OPA_COVER, 0);
            lv_obj_set_style_border_width(sw, 0, 0);
            lv_obj_set_scrollable(sw, false);
            lv_obj_set_clickable(sw, false);
        };
        mkSwatch(14, pal.accentPrimary);
        mkSwatch(36, pal.accentSecondary);

        lv_obj_t *nl = lv_label_create(card);
        lv_label_set_text(nl, pal.name);
        lv_obj_set_style_text_font(nl, &lv_font_montserrat_16, 0);
        lv_obj_set_style_text_color(nl, lv_color_hex(pal.textPrimary), 0);
        lv_obj_align(nl, LV_ALIGN_LEFT_MID, 64, 0);
        lv_obj_set_clickable(nl, false);

        lv_obj_t *chk = lv_label_create(card);
        lv_label_set_text(chk, LV_SYMBOL_OK);
        lv_obj_set_style_text_font(chk, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(chk, lv_color_hex(pal.accentPrimary), 0);
        lv_obj_align(chk, LV_ALIGN_RIGHT_MID, -14, 0);
        lv_obj_set_clickable(chk, false);

        lv_obj_add_event_cb(card, [](lv_event_t *e) {
            int idx = (int)(intptr_t)lv_obj_get_user_data((lv_obj_t *)lv_event_get_target(e));
            if (idx < 0 || idx >= theme::kThemeCount) return;
            g_app.themeId = (uint8_t)idx;
            if (!ui_is_bedtime_override_active()) {
                g_app.dayThemeId = (uint8_t)idx;
            }
            theme::set_theme(idx);
            app_state_save_theme();
            ui_grid_apply_theme();
            refreshSettingsModalTheme();
        }, LV_EVENT_CLICKED, nullptr);

        s_setThemeCards[i]  = card;
        s_setThemeChecks[i] = chk;
    }

    // Screen Brightness
    s_setBlHdr = lv_label_create(s_setModal);
    lv_label_set_text(s_setBlHdr, "Screen Brightness");
    lv_obj_set_style_text_font(s_setBlHdr, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(s_setBlHdr, lv_color_hex(p.textPrimary), 0);
    lv_obj_set_pos(s_setBlHdr, 0, 264);

    s_setBlLbl = lv_label_create(s_setModal);
    lv_label_set_text_fmt(s_setBlLbl, "%d%%", (int)g_app.brightness);
    lv_obj_set_style_text_font(s_setBlLbl, &lv_font_montserrat_18, 0);
    lv_obj_set_style_text_color(s_setBlLbl, lv_color_hex(p.accentPrimary), 0);
    lv_obj_align(s_setBlLbl, LV_ALIGN_TOP_RIGHT, 0, 262);

    s_setBlSlider = lv_slider_create(s_setModal);
    lv_obj_set_size(s_setBlSlider, 704, 22);
    lv_obj_set_pos(s_setBlSlider, 0, 294);
    lv_slider_set_range(s_setBlSlider, 10, 100);
    lv_slider_set_value(s_setBlSlider, g_app.brightness, LV_ANIM_OFF);
    lv_obj_set_style_pad_all(s_setBlSlider, 8, LV_PART_KNOB);
    lv_obj_add_event_cb(s_setBlSlider, [](lv_event_t *) {
        if (!s_setBlSlider) return;
        g_app.brightness = (uint8_t)lv_slider_get_value(s_setBlSlider);
        board_backlight_set(g_app.brightness);
        if (s_setBlLbl) lv_label_set_text_fmt(s_setBlLbl, "%d%%", (int)g_app.brightness);
    }, LV_EVENT_VALUE_CHANGED, nullptr);
    lv_obj_add_event_cb(s_setBlSlider, [](lv_event_t *) {
        app_state_save_brightness();
    }, LV_EVENT_RELEASED, nullptr);

    // Auto Bedtime schedule controls
    s_setBedtimeBtn = lv_button_create(s_setModal);
    lv_obj_set_size(s_setBedtimeBtn, 340, 40);
    lv_obj_set_pos(s_setBedtimeBtn, 0, 330);
    lv_obj_set_style_radius(s_setBedtimeBtn, 20, 0);
    lv_obj_set_style_border_width(s_setBedtimeBtn, 1, 0);
    lv_obj_set_style_shadow_width(s_setBedtimeBtn, 0, 0);
    s_setBedtimeLbl = lv_label_create(s_setBedtimeBtn);
    lv_obj_set_style_text_font(s_setBedtimeLbl, &lv_font_montserrat_14, 0);
    lv_obj_center(s_setBedtimeLbl);
    lv_obj_add_event_cb(s_setBedtimeBtn, [](lv_event_t *) {
        g_app.bedtimeAutoEnabled = !g_app.bedtimeAutoEnabled;
        app_state_save_bedtime();
        if (!g_app.bedtimeAutoEnabled) {
            ui_eval_bedtime_for_hour(-1);
        }
        refreshSettingsModalTheme();
    }, LV_EVENT_CLICKED, nullptr);

    s_setBedtimeSchedBtn = lv_button_create(s_setModal);
    lv_obj_set_size(s_setBedtimeSchedBtn, 340, 40);
    lv_obj_set_pos(s_setBedtimeSchedBtn, 364, 330);
    lv_obj_set_style_radius(s_setBedtimeSchedBtn, 20, 0);
    lv_obj_set_style_border_width(s_setBedtimeSchedBtn, 1, 0);
    lv_obj_set_style_shadow_width(s_setBedtimeSchedBtn, 0, 0);
    s_setBedtimeSchedLbl = lv_label_create(s_setBedtimeSchedBtn);
    lv_obj_set_style_text_font(s_setBedtimeSchedLbl, &lv_font_montserrat_14, 0);
    lv_obj_center(s_setBedtimeSchedLbl);
    lv_obj_add_event_cb(s_setBedtimeSchedBtn, [](lv_event_t *) {
        static const uint8_t kPresets[][2] = {
            {18, 7}, {19, 7}, {20, 7}, {20, 8}, {21, 7}
        };
        int curIdx = 0;
        for (int i = 0; i < 5; i++) {
            if (g_app.bedtimeStartHour == kPresets[i][0] && g_app.bedtimeEndHour == kPresets[i][1]) {
                curIdx = i;
                break;
            }
        }
        int nextIdx = (curIdx + 1) % 5;
        g_app.bedtimeStartHour = kPresets[nextIdx][0];
        g_app.bedtimeEndHour   = kPresets[nextIdx][1];
        app_state_save_bedtime();
        refreshSettingsBedtimeWidgets();
    }, LV_EVENT_CLICKED, nullptr);

    // Kid-safe action row
    s_setRefreshBtn = lv_button_create(s_setModal);
    lv_obj_set_size(s_setRefreshBtn, 340, 50);
    lv_obj_set_pos(s_setRefreshBtn, 0, 386);
    lv_obj_set_style_radius(s_setRefreshBtn, 25, 0);
    lv_obj_set_style_shadow_width(s_setRefreshBtn, 0, 0);
    lv_obj_add_event_cb(s_setRefreshBtn, [](lv_event_t *) {
        net_fetch_manifest();
        ui_show_toast("Checking for new cards...", false);
        dismissSettingsModal();
    }, LV_EVENT_CLICKED, nullptr);
    lv_obj_t *rl = lv_label_create(s_setRefreshBtn);
    lv_label_set_text(rl, LV_SYMBOL_REFRESH "  Check for New Cards");
    lv_obj_set_style_text_font(rl, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(rl, lv_color_white(), 0);
    lv_obj_center(rl);

    s_setPlayerBtn = lv_button_create(s_setModal);
    lv_obj_set_size(s_setPlayerBtn, 340, 50);
    lv_obj_set_pos(s_setPlayerBtn, 364, 386);
    lv_obj_set_style_radius(s_setPlayerBtn, 25, 0);
    lv_obj_set_style_border_width(s_setPlayerBtn, 1, 0);
    lv_obj_set_style_shadow_width(s_setPlayerBtn, 0, 0);
    lv_obj_add_event_cb(s_setPlayerBtn, [](lv_event_t *) {
        dismissSettingsModal();
        ui_modals_open_player();
    }, LV_EVENT_CLICKED, nullptr);
    s_setPlayerLbl = lv_label_create(s_setPlayerBtn);
    lv_label_set_text(s_setPlayerLbl, LV_SYMBOL_AUDIO "  Player & Volume");
    lv_obj_set_style_text_font(s_setPlayerLbl, &lv_font_montserrat_16, 0);
    lv_obj_center(s_setPlayerLbl);

    refreshSettingsModalTheme();
}

// =====================================================================
// 3. Developer & Settings Modal (5-tap hidden)
// =====================================================================

static lv_obj_t *s_devBackdrop = nullptr;
static lv_obj_t *s_devModal = nullptr;
static lv_obj_t *s_devLog = nullptr;
static lv_obj_t *s_devBlLbl = nullptr;
static lv_obj_t *s_devBlSlider = nullptr;
static lv_obj_t *s_devSignOutLbl = nullptr;
static lv_obj_t *s_devWipeLbl = nullptr;
static uint32_t s_devSignOutArmTick = 0;
static uint32_t s_devWipeArmTick = 0;

static void dismissDevModal() {
    if (s_devBackdrop) {
        lv_obj_delete_async(s_devBackdrop);
        s_devBackdrop = nullptr;
    }
    s_devModal = nullptr;
    s_devLog = nullptr;
    s_devBlLbl = nullptr;
    s_devBlSlider = nullptr;
    s_devSignOutLbl = nullptr;
    s_devWipeLbl = nullptr;
    s_devSignOutArmTick = 0;
    s_devWipeArmTick = 0;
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
    OtaPartitionInfo otaInfo = otaGetPartitionInfo();
    addLine("OTA: %s (%s)\n", otaInfo.runningLabel.c_str(), otaInfo.stateLabel.c_str());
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

    const auto &p = theme::current();
    s_devModal = lv_obj_create(s_devBackdrop);
    lv_obj_set_size(s_devModal, 860, 520);
    lv_obj_center(s_devModal);
    lv_obj_set_style_bg_color(s_devModal, lv_color_hex(p.bgBar), 0);
    lv_obj_set_style_bg_opa(s_devModal, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(s_devModal, lv_color_hex(p.borderMuted), 0);
    lv_obj_set_style_border_width(s_devModal, 1, 0);
    lv_obj_set_style_radius(s_devModal, 24, 0);
    lv_obj_set_style_pad_all(s_devModal, 24, 0);
    lv_obj_set_scrollable(s_devModal, false);

    lv_obj_t *t = lv_label_create(s_devModal);
    lv_label_set_text(t, "Developer & Settings");
    lv_obj_set_style_text_font(t, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(t, lv_color_hex(p.textPrimary), 0);
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, 0, 0);

    // Left column: Brightness + actions
    lv_obj_t *blTitle = lv_label_create(s_devModal);
    lv_label_set_text(blTitle, "Screen Brightness");
    lv_obj_set_style_text_font(blTitle, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(blTitle, lv_color_hex(p.textPrimary), 0);
    lv_obj_align(blTitle, LV_ALIGN_TOP_LEFT, 0, 48);

    s_devBlLbl = lv_label_create(s_devModal);
    lv_label_set_text_fmt(s_devBlLbl, "%d%%", (int)g_app.brightness);
    lv_obj_set_style_text_font(s_devBlLbl, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(s_devBlLbl, lv_color_hex(p.accentPrimary), 0);
    lv_obj_align(s_devBlLbl, LV_ALIGN_TOP_LEFT, 236, 48);

    s_devBlSlider = lv_slider_create(s_devModal);
    lv_obj_set_size(s_devBlSlider, 280, 20);
    lv_obj_align(s_devBlSlider, LV_ALIGN_TOP_LEFT, 0, 82);
    lv_slider_set_range(s_devBlSlider, 10, 100);
    lv_slider_set_value(s_devBlSlider, g_app.brightness, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(s_devBlSlider, lv_color_hex(p.bgElevated), LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_devBlSlider, lv_color_hex(p.accentPrimary), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s_devBlSlider, p.isLight ? lv_color_hex(p.accentPrimary) : lv_color_white(), LV_PART_KNOB);
    lv_obj_add_event_cb(s_devBlSlider, [](lv_event_t *) {
        if (!s_devBlSlider) return;
        g_app.brightness = (uint8_t)lv_slider_get_value(s_devBlSlider);
        board_backlight_set(g_app.brightness);
        if (s_devBlLbl) lv_label_set_text_fmt(s_devBlLbl, "%d%%", (int)g_app.brightness);
    }, LV_EVENT_VALUE_CHANGED, nullptr);
    lv_obj_add_event_cb(s_devBlSlider, [](lv_event_t *) {
        app_state_save_brightness();
    }, LV_EVENT_RELEASED, nullptr);

    auto mkActionBtn = [&](const char *txt, int y, int h, lv_event_cb_t cb, uint32_t col, uint32_t txtCol) -> lv_obj_t * {
        lv_obj_t *b = lv_button_create(s_devModal);
        lv_obj_set_size(b, 280, h);
        lv_obj_set_style_bg_color(b, lv_color_hex(col), 0);
        lv_obj_set_style_radius(b, 12, 0);
        lv_obj_set_style_shadow_width(b, 0, 0);
        lv_obj_align(b, LV_ALIGN_TOP_LEFT, 0, y);
        lv_obj_t *l = lv_label_create(b);
        lv_label_set_text(l, txt);
        lv_obj_set_style_text_font(l, &lv_font_montserrat_16, 0);
        lv_obj_set_style_text_color(l, lv_color_hex(txtCol), 0);
        lv_obj_center(l);
        lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, nullptr);
        return l;
    };

    mkActionBtn("Refresh Library", 132, 44, [](lv_event_t *) {
        net_fetch_manifest();
        dismissDevModal();
    }, p.accentPrimary, 0xFFFFFFu);

    mkActionBtn("Refresh Telemetry", 184, 44, [](lv_event_t *) {
        net_fetch_devices();
        populateDevTelemetry();
    }, p.bgElevated, p.textPrimary);

    mkActionBtn("Check for Updates", 236, 44, [](lv_event_t *) {
        dismissDevModal();
        ui_modals_open_ota();
    }, theme::kAccentGreen, 0xFFFFFFu);

    s_devSignOutLbl = mkActionBtn("Sign Out (Re-pair)", 288, 44, [](lv_event_t *) {
        uint32_t now = lv_tick_get();
        if (s_devSignOutArmTick != 0 && (now - s_devSignOutArmTick) <= 4000u) {
            dismissDevModal();
            net_sign_out();
            return;
        }
        s_devSignOutArmTick = now ? now : 1u;
        s_devWipeArmTick = 0;
        if (s_devSignOutLbl) lv_label_set_text(s_devSignOutLbl, "Tap again to Sign Out");
        if (s_devWipeLbl) lv_label_set_text(s_devWipeLbl, "Wipe SD Cache & Reboot");
    }, theme::kAccentAmber, 0xFFFFFFu);

    s_devWipeLbl = mkActionBtn("Wipe SD Cache & Reboot", 340, 44, [](lv_event_t *) {
        uint32_t now = lv_tick_get();
        if (s_devWipeArmTick != 0 && (now - s_devWipeArmTick) <= 4000u) {
            dismissDevModal();
            cover_cache_clear(ui_grid_detach_cover_dsc);
            sdcache::purge();
            esp_restart();
            return;
        }
        s_devWipeArmTick = now ? now : 1u;
        s_devSignOutArmTick = 0;
        if (s_devWipeLbl) lv_label_set_text(s_devWipeLbl, "Tap again to Wipe & Reboot");
        if (s_devSignOutLbl) lv_label_set_text(s_devSignOutLbl, "Sign Out (Re-pair)");
    }, theme::kAccentRed, 0xFFFFFFu);

    mkActionBtn("Close", 418, 48, [](lv_event_t *) { dismissDevModal(); }, p.bgElevated, p.textPrimary);

    // Right column: live telemetry panel
    lv_obj_t *logBox = lv_obj_create(s_devModal);
    lv_obj_set_size(logBox, 500, 420);
    lv_obj_align(logBox, LV_ALIGN_TOP_RIGHT, 0, 48);
    lv_obj_set_style_bg_color(logBox, lv_color_hex(p.bgCanvas), 0);
    lv_obj_set_style_border_width(logBox, 1, 0);
    lv_obj_set_style_border_color(logBox, lv_color_hex(p.borderMuted), 0);
    lv_obj_set_style_radius(logBox, 14, 0);
    lv_obj_set_style_pad_all(logBox, 16, 0);

    s_devLog = lv_label_create(logBox);
    lv_obj_set_width(s_devLog, 464);
    lv_label_set_long_mode(s_devLog, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_font(s_devLog, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(s_devLog, lv_color_hex(p.textPrimary), 0);
    lv_obj_set_style_text_line_space(s_devLog, 6, 0);
    populateDevTelemetry();
}

// =====================================================================
// 4. Firmware Update (OTA) Modal
// =====================================================================

static lv_obj_t *s_otaBackdrop = nullptr;
static lv_obj_t *s_otaModal = nullptr;
static lv_obj_t *s_otaVerLbl = nullptr;
static lv_obj_t *s_otaStatusLbl = nullptr;
static lv_obj_t *s_otaBar = nullptr;
static lv_obj_t *s_otaWarnLbl = nullptr;
static lv_obj_t *s_otaPrimaryBtn = nullptr;
static lv_obj_t *s_otaPrimaryLbl = nullptr;
static lv_obj_t *s_otaCloseBtn = nullptr;
static lv_obj_t *s_otaChanRow = nullptr;
static lv_obj_t *s_otaChanStableBtn = nullptr;
static lv_obj_t *s_otaChanStableLbl = nullptr;
static lv_obj_t *s_otaChanUnstableBtn = nullptr;
static lv_obj_t *s_otaChanUnstableLbl = nullptr;
static NetOtaStatus s_otaModalState;

static bool isOtaBusyState(OtaState st) {
    return st == OtaState::Downloading || st == OtaState::Verifying || st == OtaState::Rebooting;
}

static void dismissOtaModal() {
    if (s_otaBackdrop) {
        lv_obj_delete_async(s_otaBackdrop);
        s_otaBackdrop = nullptr;
    }
    s_otaModal = nullptr;
    s_otaVerLbl = nullptr;
    s_otaStatusLbl = nullptr;
    s_otaBar = nullptr;
    s_otaWarnLbl = nullptr;
    s_otaPrimaryBtn = nullptr;
    s_otaPrimaryLbl = nullptr;
    s_otaCloseBtn = nullptr;
    s_otaChanRow = nullptr;
    s_otaChanStableBtn = nullptr;
    s_otaChanStableLbl = nullptr;
    s_otaChanUnstableBtn = nullptr;
    s_otaChanUnstableLbl = nullptr;
}

static void updateOtaChannelWidgets(bool busy) {
    const auto &p = theme::current();
    bool unstable = (g_app.otaChannel == 1);
    if (s_otaChanRow) {
        lv_obj_set_hidden(s_otaChanRow, busy);
    }
    if (s_otaChanStableBtn && s_otaChanStableLbl) {
        lv_obj_set_style_bg_color(
            s_otaChanStableBtn, lv_color_hex(!unstable ? p.accentPrimary : p.bgElevated), 0);
        lv_obj_set_style_bg_opa(
            s_otaChanStableBtn, !unstable ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_set_style_text_color(
            s_otaChanStableLbl, !unstable ? lv_color_white() : lv_color_hex(p.textMuted), 0);
    }
    if (s_otaChanUnstableBtn && s_otaChanUnstableLbl) {
        lv_obj_set_style_bg_color(
            s_otaChanUnstableBtn, lv_color_hex(unstable ? theme::kAccentAmber : p.bgElevated), 0);
        lv_obj_set_style_bg_opa(
            s_otaChanUnstableBtn, unstable ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_set_style_text_color(
            s_otaChanUnstableLbl, unstable ? lv_color_white() : lv_color_hex(p.textMuted), 0);
    }
}

static void renderOtaModalState() {
    if (!s_otaModal) return;
    const auto &p = theme::current();
    const NetOtaStatus &st = s_otaModalState;
    bool busy = isOtaBusyState(st.state);

    if (s_otaVerLbl) {
        if (!st.latestVersion.empty() && st.state == OtaState::Available) {
            lv_label_set_text_fmt(s_otaVerLbl, "Current: v%s   ->   Latest: v%s",
                                  YOTO_TOUCH_VERSION, st.latestVersion.c_str());
        } else {
            lv_label_set_text_fmt(s_otaVerLbl, "Current version: v%s", YOTO_TOUCH_VERSION);
        }
    }

    if (s_otaStatusLbl) {
        std::string txt = st.message;
        if (txt.empty()) {
            switch (st.state) {
            case OtaState::Idle:        txt = "Ready to check for updates."; break;
            case OtaState::Checking:    txt = "Checking for updates..."; break;
            case OtaState::UpToDate:    txt = "You are up to date."; break;
            case OtaState::Available:   txt = "A new firmware version is available."; break;
            case OtaState::Downloading: txt = "Downloading firmware..."; break;
            case OtaState::Verifying:   txt = "Verifying firmware..."; break;
            case OtaState::Rebooting:   txt = "Update installed! Rebooting..."; break;
            case OtaState::Error:       txt = "Update failed."; break;
            }
        }
        lv_label_set_text(s_otaStatusLbl, txt.c_str());
        uint32_t col = p.textPrimary;
        if (st.state == OtaState::Error) col = theme::kAccentRed;
        else if (st.state == OtaState::UpToDate || st.state == OtaState::Rebooting) col = theme::kAccentGreen;
        else if (st.state == OtaState::Available) col = p.accentPrimary;
        lv_obj_set_style_text_color(s_otaStatusLbl, lv_color_hex(col), 0);
    }

    if (s_otaBar) {
        lv_obj_set_hidden(s_otaBar, !busy);
        int barVal = (st.percent >= 0) ? std::min(100, st.percent) : 0;
        lv_bar_set_value(s_otaBar, barVal, LV_ANIM_OFF);
    }

    if (s_otaWarnLbl) {
        lv_obj_set_hidden(s_otaWarnLbl, !busy);
    }

    if (s_otaCloseBtn) {
        lv_obj_set_hidden(s_otaCloseBtn, busy);
    }
    updateOtaChannelWidgets(busy);

    if (s_otaPrimaryBtn && s_otaPrimaryLbl) {
        bool showPrimary = false;
        const char *btnText = "Check Again";
        uint32_t btnColor = p.accentPrimary;

        if (st.state == OtaState::Available) {
            showPrimary = true;
            btnText = "Install Update";
            btnColor = theme::kAccentGreen;
        } else if (st.state == OtaState::Error) {
            showPrimary = true;
            btnText = "Retry";
            btnColor = p.accentPrimary;
        } else if (st.state == OtaState::Idle || st.state == OtaState::UpToDate) {
            showPrimary = true;
            btnText = "Check Again";
            btnColor = p.accentPrimary;
        }

        lv_obj_set_hidden(s_otaPrimaryBtn, !showPrimary);
        lv_label_set_text(s_otaPrimaryLbl, btnText);
        lv_obj_set_style_bg_color(s_otaPrimaryBtn, lv_color_hex(btnColor), 0);
    }
}

void ui_modals_on_ota_status(const NetOtaStatus &st) {
    s_otaModalState = st;
    if (s_otaModal) {
        renderOtaModalState();
    }
}

void ui_modals_open_ota() {
    if (s_otaModal) return;
    const auto &p = theme::current();

    s_otaModalState = net_get_ota_status();

    s_otaBackdrop = lv_obj_create(lv_screen_active());
    lv_obj_set_size(s_otaBackdrop, BOARD_LCD_H_RES, BOARD_LCD_V_RES);
    lv_obj_align(s_otaBackdrop, LV_ALIGN_CENTER, 0, 0);
    lv_obj_set_style_bg_color(s_otaBackdrop, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_otaBackdrop, LV_OPA_70, 0);
    lv_obj_set_style_border_width(s_otaBackdrop, 0, 0);
    lv_obj_set_style_radius(s_otaBackdrop, 0, 0);
    lv_obj_set_style_pad_all(s_otaBackdrop, 0, 0);
    lv_obj_set_scrollable(s_otaBackdrop, false);
    lv_obj_set_clickable(s_otaBackdrop, true);
    lv_obj_set_gesture_bubble(s_otaBackdrop, false);
    lv_obj_add_event_cb(s_otaBackdrop, [](lv_event_t *e) {
        if (lv_event_get_target(e) == lv_event_get_current_target(e) &&
            !isOtaBusyState(s_otaModalState.state)) {
            dismissOtaModal();
        }
    }, LV_EVENT_CLICKED, nullptr);

    s_otaModal = lv_obj_create(s_otaBackdrop);
    lv_obj_set_size(s_otaModal, 640, 340);
    lv_obj_center(s_otaModal);
    lv_obj_set_style_bg_color(s_otaModal, lv_color_hex(p.bgBar), 0);
    lv_obj_set_style_bg_opa(s_otaModal, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(s_otaModal, lv_color_hex(p.borderMuted), 0);
    lv_obj_set_style_border_width(s_otaModal, 1, 0);
    lv_obj_set_style_radius(s_otaModal, 24, 0);
    lv_obj_set_style_pad_all(s_otaModal, 28, 0);
    lv_obj_set_scrollable(s_otaModal, false);

    lv_obj_t *title = lv_label_create(s_otaModal);
    lv_label_set_text(title, LV_SYMBOL_DOWNLOAD "  Firmware Update");
    lv_obj_set_style_text_font(title, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(p.textPrimary), 0);
    lv_obj_set_pos(title, 0, 0);

    // Stable / Unstable channel toggle
    s_otaChanRow = lv_obj_create(s_otaModal);
    lv_obj_set_size(s_otaChanRow, 204, 36);
    lv_obj_align(s_otaChanRow, LV_ALIGN_TOP_RIGHT, 0, -2);
    lv_obj_set_style_bg_color(s_otaChanRow, lv_color_hex(p.bgElevated), 0);
    lv_obj_set_style_border_width(s_otaChanRow, 1, 0);
    lv_obj_set_style_border_color(s_otaChanRow, lv_color_hex(p.borderMuted), 0);
    lv_obj_set_style_radius(s_otaChanRow, 18, 0);
    lv_obj_set_style_pad_all(s_otaChanRow, 3, 0);
    lv_obj_set_style_pad_column(s_otaChanRow, 3, 0);
    lv_obj_set_flex_flow(s_otaChanRow, LV_FLEX_FLOW_ROW);
    lv_obj_set_scrollable(s_otaChanRow, false);

    auto mkChanBtn = [&](const char *lbl, uint8_t ch, lv_obj_t **outLbl) {
        lv_obj_t *b = lv_button_create(s_otaChanRow);
        lv_obj_set_height(b, 28);
        lv_obj_set_flex_grow(b, 1);
        lv_obj_set_style_radius(b, 14, 0);
        lv_obj_set_style_shadow_width(b, 0, 0);
        lv_obj_set_style_border_width(b, 0, 0);
        lv_obj_set_style_pad_all(b, 0, 0);
        lv_obj_t *l = lv_label_create(b);
        lv_label_set_text(l, lbl);
        lv_obj_set_style_text_font(l, &lv_font_montserrat_12, 0);
        lv_obj_center(l);
        if (outLbl) *outLbl = l;
        lv_obj_add_event_cb(b, [](lv_event_t *e) {
            if (isOtaBusyState(s_otaModalState.state)) return;
            uint8_t want = (uint8_t)(intptr_t)lv_event_get_user_data(e);
            g_app.otaChannel = want;
            app_state_save_ota_channel();
            s_otaModalState = NetOtaStatus{};
            s_otaModalState.state = OtaState::Checking;
            s_otaModalState.currentVersion = YOTO_TOUCH_VERSION;
            s_otaModalState.message = (want == 1)
                                          ? "Checking Unstable channel..."
                                          : "Checking Stable channel...";
            renderOtaModalState();
            net_ota_check(app_state_ota_manifest_url(), want == 1);
        }, LV_EVENT_CLICKED, (void *)(intptr_t)ch);
        return b;
    };
    s_otaChanStableBtn   = mkChanBtn("Stable", 0, &s_otaChanStableLbl);
    s_otaChanUnstableBtn = mkChanBtn("Unstable", 1, &s_otaChanUnstableLbl);

    s_otaVerLbl = lv_label_create(s_otaModal);
    lv_obj_set_style_text_font(s_otaVerLbl, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(s_otaVerLbl, lv_color_hex(p.textMuted), 0);
    lv_obj_set_pos(s_otaVerLbl, 0, 44);

    s_otaStatusLbl = lv_label_create(s_otaModal);
    lv_obj_set_width(s_otaStatusLbl, 584);
    lv_label_set_long_mode(s_otaStatusLbl, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_font(s_otaStatusLbl, &lv_font_montserrat_18, 0);
    lv_obj_set_style_text_color(s_otaStatusLbl, lv_color_hex(p.textPrimary), 0);
    lv_obj_set_pos(s_otaStatusLbl, 0, 92);

    s_otaBar = lv_bar_create(s_otaModal);
    lv_obj_set_size(s_otaBar, 584, 18);
    lv_obj_set_pos(s_otaBar, 0, 152);
    lv_bar_set_range(s_otaBar, 0, 100);
    lv_obj_set_style_radius(s_otaBar, 9, LV_PART_MAIN);
    lv_obj_set_style_radius(s_otaBar, 9, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s_otaBar, lv_color_hex(p.bgElevated), LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_otaBar, lv_color_hex(theme::kAccentGreen), LV_PART_INDICATOR);

    s_otaWarnLbl = lv_label_create(s_otaModal);
    lv_label_set_text(s_otaWarnLbl, "Do not unplug power during update.");
    lv_obj_set_style_text_font(s_otaWarnLbl, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(s_otaWarnLbl, lv_color_hex(theme::kAccentAmber), 0);
    lv_obj_set_pos(s_otaWarnLbl, 0, 184);

    s_otaCloseBtn = lv_button_create(s_otaModal);
    lv_obj_set_size(s_otaCloseBtn, 140, 48);
    lv_obj_align(s_otaCloseBtn, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_obj_set_style_bg_color(s_otaCloseBtn, lv_color_hex(p.bgElevated), 0);
    lv_obj_set_style_radius(s_otaCloseBtn, 24, 0);
    lv_obj_set_style_shadow_width(s_otaCloseBtn, 0, 0);
    lv_obj_add_event_cb(s_otaCloseBtn, [](lv_event_t *) {
        if (!isOtaBusyState(s_otaModalState.state)) {
            dismissOtaModal();
        }
    }, LV_EVENT_CLICKED, nullptr);
    lv_obj_t *cl = lv_label_create(s_otaCloseBtn);
    lv_label_set_text(cl, "Close");
    lv_obj_set_style_text_font(cl, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(cl, lv_color_hex(p.textPrimary), 0);
    lv_obj_center(cl);

    s_otaPrimaryBtn = lv_button_create(s_otaModal);
    lv_obj_set_size(s_otaPrimaryBtn, 220, 48);
    lv_obj_align(s_otaPrimaryBtn, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    lv_obj_set_style_bg_color(s_otaPrimaryBtn, lv_color_hex(p.accentPrimary), 0);
    lv_obj_set_style_radius(s_otaPrimaryBtn, 24, 0);
    lv_obj_set_style_shadow_width(s_otaPrimaryBtn, 0, 0);
    lv_obj_add_event_cb(s_otaPrimaryBtn, [](lv_event_t *) {
        if (s_otaModalState.state == OtaState::Available) {
            std::string url = s_otaModalState.firmwareUrl;
            std::string ver = s_otaModalState.latestVersion;
            std::string sha = s_otaModalState.expectedSha256;
            s_otaModalState.state = OtaState::Downloading;
            s_otaModalState.percent = 0;
            s_otaModalState.message = "Starting download...";
            renderOtaModalState();
            net_ota_install(url, ver, sha);
        } else if (!isOtaBusyState(s_otaModalState.state) &&
                   s_otaModalState.state != OtaState::Checking) {
            s_otaModalState.state = OtaState::Checking;
            s_otaModalState.message = "Checking for updates...";
            renderOtaModalState();
            net_ota_check(app_state_ota_manifest_url(), g_app.otaChannel == 1);
        }
    }, LV_EVENT_CLICKED, nullptr);
    s_otaPrimaryLbl = lv_label_create(s_otaPrimaryBtn);
    lv_label_set_text(s_otaPrimaryLbl, "Check Again");
    lv_obj_set_style_text_font(s_otaPrimaryLbl, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(s_otaPrimaryLbl, lv_color_white(), 0);
    lv_obj_center(s_otaPrimaryLbl);

    renderOtaModalState();

    if (!isOtaBusyState(s_otaModalState.state) && s_otaModalState.state != OtaState::Checking) {
        s_otaModalState.state = OtaState::Checking;
        s_otaModalState.message = "Checking for updates...";
        renderOtaModalState();
        net_ota_check(app_state_ota_manifest_url(), g_app.otaChannel == 1);
    }
}
