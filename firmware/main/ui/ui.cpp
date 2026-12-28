// ui.cpp — Top-level UI lifecycle, boot splash, QR auth overlay, and 30ms
// mailbox / idle-backlight / background-prefetch polling timer.
#include "ui.h"
#include "ui_internal.h"
#include "ui_theme.h"

#include <algorithm>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_lvgl_port.h"
#include "esp_timer.h"
#include "lvgl.h"

#include "app/app_state.h"
#include "app/config.h"
#include "board/board.h"
#include "net/net_task.h"
#include "net/ota_update.h"
#include "storage/sd_cache.h"

static const char *TAG = "ui";

static lv_obj_t *s_bootSplash = nullptr;
static lv_obj_t *s_bootSplashLabel = nullptr;

static lv_obj_t *s_setupOverlay = nullptr;
static lv_obj_t *s_authOverlay = nullptr;
static std::string s_authShownCode;

static bool s_screenDimmed = false;
static bool s_bedtimeOverrideActive = false;
static uint32_t s_lastPrefetchMs = 0;
static uint32_t s_lastDevPollMs = 0;
static uint32_t s_lastBedtimeCheckMs = 0;
static uint64_t s_lastLocalActionMs = 0;
static uint64_t s_uiStartMs = 0;
static bool s_otaConfirmed = false;

static lv_obj_t *s_toastBox = nullptr;
static lv_timer_t *s_toastTimer = nullptr;
static lv_timer_t *s_saveUiTimer = nullptr;

static uint64_t nowMs() {
    return (uint64_t)(esp_timer_get_time() / 1000ULL);
}

void ui_set_boot_splash_text(const char *text) {
    if (s_bootSplashLabel) {
        lv_label_set_text(s_bootSplashLabel, text ? text : "Waking up...");
    }
}

void ui_hide_boot_splash() {
    if (!s_bootSplash) return;
    lv_obj_delete_async(s_bootSplash);
    s_bootSplash = nullptr;
    s_bootSplashLabel = nullptr;
}

void ui_hide_setup_overlay() {
    if (s_setupOverlay) {
        lv_obj_delete_async(s_setupOverlay);
        s_setupOverlay = nullptr;
    }
}

void ui_show_setup_overlay() {
    if (s_setupOverlay) return;
    ui_hide_boot_splash();

    s_setupOverlay = lv_obj_create(lv_screen_active());
    lv_obj_set_size(s_setupOverlay, BOARD_LCD_H_RES, BOARD_LCD_V_RES);
    lv_obj_align(s_setupOverlay, LV_ALIGN_CENTER, 0, 0);
    lv_obj_set_style_bg_color(s_setupOverlay, lv_color_hex(theme::kBgBar), 0);
    lv_obj_set_style_bg_opa(s_setupOverlay, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_setupOverlay, 0, 0);
    lv_obj_set_style_radius(s_setupOverlay, 0, 0);
    lv_obj_set_style_pad_all(s_setupOverlay, 40, 0);
    lv_obj_set_scrollable(s_setupOverlay, false);
    lv_obj_set_flex_flow(s_setupOverlay, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_setupOverlay, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(s_setupOverlay, 48, 0);

    lv_obj_t *qrBox = lv_obj_create(s_setupOverlay);
    lv_obj_set_size(qrBox, 288, 288);
    lv_obj_set_style_bg_color(qrBox, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(qrBox, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(qrBox, 20, 0);
    lv_obj_set_style_border_width(qrBox, 0, 0);
    lv_obj_set_style_pad_all(qrBox, 14, 0);
    lv_obj_set_scrollable(qrBox, false);

    lv_obj_t *qr = lv_qrcode_create(qrBox);
    lv_qrcode_set_size(qr, 260);
    lv_qrcode_set_dark_color(qr, lv_color_hex(theme::kBgCanvas));
    lv_qrcode_set_light_color(qr, lv_color_white());
    lv_qrcode_update(qr, YOTO_WEB_INSTALLER_URL, strlen(YOTO_WEB_INSTALLER_URL));
    lv_obj_center(qr);

    lv_obj_t *col = lv_obj_create(s_setupOverlay);
    lv_obj_set_size(col, 520, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(col, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(col, 0, 0);
    lv_obj_set_style_pad_all(col, 0, 0);
    lv_obj_set_scrollable(col, false);
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(col, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(col, 14, 0);

    lv_obj_t *title = lv_label_create(col);
    lv_label_set_text(title, LV_SYMBOL_SETTINGS "  Setup yoto-touch");
    lv_obj_set_style_text_font(title, &lv_font_montserrat_32, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(theme::kTextPrimary), 0);

    lv_obj_t *sub = lv_label_create(col);
    lv_label_set_text(sub, "Configure Wi-Fi and your Yoto Client ID over USB:");
    lv_obj_set_width(sub, 520);
    lv_label_set_long_mode(sub, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_font(sub, &lv_font_montserrat_18, 0);
    lv_obj_set_style_text_color(sub, lv_color_hex(theme::kTextMuted), 0);

    lv_obj_t *urlLbl = lv_label_create(col);
    lv_label_set_text(urlLbl, YOTO_WEB_INSTALLER_URL);
    lv_obj_set_width(urlLbl, 520);
    lv_label_set_long_mode(urlLbl, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_font(urlLbl, &lv_font_montserrat_18, 0);
    lv_obj_set_style_text_color(urlLbl, lv_color_hex(theme::kAccentBlue), 0);

    lv_obj_t *steps = lv_label_create(col);
    lv_label_set_text(steps,
        "1. Keep this display plugged into your computer via USB-C.\n"
        "2. Open the installer URL above in desktop Chrome or Edge.\n"
        "3. Click Connect Board, enter Wi-Fi + Client ID, then Save & Reboot.");
    lv_obj_set_width(steps, 520);
    lv_label_set_long_mode(steps, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_font(steps, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(steps, lv_color_hex(theme::kTextPrimary), 0);
    lv_obj_set_style_text_line_space(steps, 6, 0);
}

void ui_hide_auth_overlay() {
    if (s_authOverlay) {
        lv_obj_delete_async(s_authOverlay);
        s_authOverlay = nullptr;
    }
    s_authShownCode.clear();
}

void ui_show_auth_overlay(const std::string &userCode, const std::string &uri) {
    if (s_authOverlay && s_authShownCode == userCode) return;
    if (s_authOverlay) {
        lv_obj_delete(s_authOverlay);
        s_authOverlay = nullptr;
    }
    s_authShownCode = userCode;

    s_authOverlay = lv_obj_create(lv_screen_active());
    lv_obj_set_size(s_authOverlay, BOARD_LCD_H_RES, BOARD_LCD_V_RES);
    lv_obj_align(s_authOverlay, LV_ALIGN_CENTER, 0, 0);
    lv_obj_set_style_bg_color(s_authOverlay, lv_color_hex(theme::kBgBar), 0);
    lv_obj_set_style_bg_opa(s_authOverlay, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_authOverlay, 0, 0);
    lv_obj_set_style_radius(s_authOverlay, 0, 0);
    lv_obj_set_style_pad_all(s_authOverlay, 40, 0);
    lv_obj_set_scrollable(s_authOverlay, false);
    lv_obj_set_flex_flow(s_authOverlay, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_authOverlay, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(s_authOverlay, 48, 0);

    std::string qrUrl = uri;
    if (!qrUrl.empty() && qrUrl.find('?') == std::string::npos && !userCode.empty()) {
        qrUrl += "?user_code=" + userCode;
    }

    lv_obj_t *qrBox = lv_obj_create(s_authOverlay);
    lv_obj_set_size(qrBox, 288, 288);
    lv_obj_set_style_bg_color(qrBox, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(qrBox, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(qrBox, 20, 0);
    lv_obj_set_style_border_width(qrBox, 0, 0);
    lv_obj_set_style_pad_all(qrBox, 14, 0);
    lv_obj_set_scrollable(qrBox, false);

    lv_obj_t *qr = lv_qrcode_create(qrBox);
    lv_qrcode_set_size(qr, 260);
    lv_qrcode_set_dark_color(qr, lv_color_hex(theme::kBgCanvas));
    lv_qrcode_set_light_color(qr, lv_color_white());
    if (!qrUrl.empty()) {
        lv_qrcode_update(qr, qrUrl.c_str(), qrUrl.size());
    }
    lv_obj_center(qr);

    lv_obj_t *col = lv_obj_create(s_authOverlay);
    lv_obj_set_size(col, 480, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(col, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(col, 0, 0);
    lv_obj_set_style_pad_all(col, 0, 0);
    lv_obj_set_scrollable(col, false);
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(col, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(col, 14, 0);

    lv_obj_t *title = lv_label_create(col);
    lv_label_set_text(title, LV_SYMBOL_WIFI "  Sign in to Yoto");
    lv_obj_set_style_text_font(title, &lv_font_montserrat_32, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(theme::kTextPrimary), 0);

    lv_obj_t *inst = lv_label_create(col);
    lv_label_set_text(inst, "Scan the QR code with your phone, or visit:");
    lv_obj_set_style_text_font(inst, &lv_font_montserrat_18, 0);
    lv_obj_set_style_text_color(inst, lv_color_hex(theme::kTextMuted), 0);

    lv_obj_t *urlLbl = lv_label_create(col);
    lv_label_set_text(urlLbl, uri.c_str());
    lv_obj_set_width(urlLbl, 480);
    lv_label_set_long_mode(urlLbl, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_font(urlLbl, &lv_font_montserrat_18, 0);
    lv_obj_set_style_text_color(urlLbl, lv_color_hex(theme::kAccentBlue), 0);

    lv_obj_t *inst2 = lv_label_create(col);
    lv_label_set_text(inst2, "and enter code:");
    lv_obj_set_style_text_font(inst2, &lv_font_montserrat_18, 0);
    lv_obj_set_style_text_color(inst2, lv_color_hex(theme::kTextMuted), 0);

    lv_obj_t *codeLbl = lv_label_create(col);
    lv_label_set_text(codeLbl, userCode.empty() ? "----" : userCode.c_str());
    lv_obj_set_style_text_font(codeLbl, &lv_font_montserrat_48, 0);
    lv_obj_set_style_text_color(codeLbl, lv_color_hex(theme::kAccentGreen), 0);
    lv_obj_set_style_text_letter_space(codeLbl, 8, 0);

    lv_obj_t *wait = lv_label_create(col);
    lv_label_set_text(wait, "Waiting for authorization...");
    lv_obj_set_style_text_font(wait, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(wait, lv_color_hex(theme::kTextMuted), 0);
}

static void buildBootSplash(lv_obj_t *scr) {
    s_bootSplash = lv_obj_create(scr);
    lv_obj_set_size(s_bootSplash, BOARD_LCD_H_RES, BOARD_LCD_V_RES);
    lv_obj_align(s_bootSplash, LV_ALIGN_TOP_LEFT, 0, 0);
    lv_obj_set_style_bg_color(s_bootSplash, lv_color_hex(theme::kBgCanvas), 0);
    lv_obj_set_style_bg_opa(s_bootSplash, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_bootSplash, 0, 0);
    lv_obj_set_style_radius(s_bootSplash, 0, 0);
    lv_obj_set_scrollable(s_bootSplash, false);

    lv_obj_t *brand = lv_label_create(s_bootSplash);
    lv_label_set_text(brand, "yoto-touch");
    lv_obj_set_style_text_font(brand, &lv_font_montserrat_48, 0);
    lv_obj_set_style_text_color(brand, lv_color_hex(theme::kAccentBlue), 0);
    lv_obj_align(brand, LV_ALIGN_CENTER, 0, -68);

    lv_obj_t *spinner = lv_spinner_create(s_bootSplash);
    lv_obj_set_size(spinner, 56, 56);
    lv_obj_align(spinner, LV_ALIGN_CENTER, 0, 0);
    lv_obj_set_style_arc_color(spinner, lv_color_hex(theme::kBgElevated), 0);
    lv_obj_set_style_arc_color(spinner, lv_color_hex(theme::kAccentBlue), LV_PART_INDICATOR);

    s_bootSplashLabel = lv_label_create(s_bootSplash);
    lv_label_set_text(s_bootSplashLabel, "Waking up...");
    lv_obj_set_style_text_font(s_bootSplashLabel, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(s_bootSplashLabel, lv_color_hex(theme::kTextPrimary), 0);
    lv_obj_align(s_bootSplashLabel, LV_ALIGN_CENTER, 0, 68);
}

static void dismissToast() {
    if (s_toastTimer) {
        lv_timer_delete(s_toastTimer);
        s_toastTimer = nullptr;
    }
    if (s_toastBox) {
        lv_obj_delete_async(s_toastBox);
        s_toastBox = nullptr;
    }
}

void ui_show_toast(const std::string &msg, bool isError) {
    if (msg.empty()) return;
    dismissToast();

    s_toastBox = lv_obj_create(lv_layer_top());
    lv_obj_set_size(s_toastBox, LV_SIZE_CONTENT, 46);
    lv_obj_set_style_max_width(s_toastBox, 720, 0);
    lv_obj_align(s_toastBox, LV_ALIGN_BOTTOM_MID, 0, -86);
    const auto &p = theme::current();
    lv_obj_set_style_bg_color(s_toastBox, lv_color_hex(p.bgBar), 0);
    lv_obj_set_style_bg_opa(s_toastBox, LV_OPA_90, 0);
    lv_obj_set_style_border_width(s_toastBox, 2, 0);
    lv_obj_set_style_border_color(
        s_toastBox, lv_color_hex(isError ? theme::kAccentRed : p.accentPlay), 0);
    lv_obj_set_style_radius(s_toastBox, 23, 0);
    lv_obj_set_style_pad_hor(s_toastBox, 22, 0);
    lv_obj_set_style_pad_ver(s_toastBox, 8, 0);
    lv_obj_set_scrollable(s_toastBox, false);
    lv_obj_set_clickable(s_toastBox, false);

    lv_obj_t *lbl = lv_label_create(s_toastBox);
    lv_label_set_text(lbl, msg.c_str());
    lv_label_set_long_mode(lbl, LV_LABEL_LONG_DOT);
    lv_obj_set_style_max_width(lbl, 676, 0);
    lv_obj_set_style_text_font(lbl, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(
        lbl, lv_color_hex(isError ? theme::kAccentRed : p.textPrimary), 0);
    lv_obj_center(lbl);

    s_toastTimer = lv_timer_create([](lv_timer_t *t) {
        s_toastTimer = nullptr;
        lv_timer_delete(t);
        if (s_toastBox) {
            lv_obj_delete_async(s_toastBox);
            s_toastBox = nullptr;
        }
    }, 2600, nullptr);
    lv_timer_set_repeat_count(s_toastTimer, 1);
}

void ui_note_local_playback_action() {
    s_lastLocalActionMs = nowMs();
}

void ui_schedule_save_ui() {
    if (s_saveUiTimer) {
        lv_timer_reset(s_saveUiTimer);
        return;
    }
    s_saveUiTimer = lv_timer_create([](lv_timer_t *t) {
        s_saveUiTimer = nullptr;
        lv_timer_delete(t);
        app_state_save_ui();
    }, 3000, nullptr);
    lv_timer_set_repeat_count(s_saveUiTimer, 1);
}

bool ui_is_bedtime_override_active() {
    return s_bedtimeOverrideActive;
}

static uint32_t effectiveActiveBrightness() {
    if (s_bedtimeOverrideActive) {
        return std::min((uint32_t)g_app.brightness, (uint32_t)g_app.bedtimeBrightness);
    }
    return (uint32_t)g_app.brightness;
}

void ui_play_card_now(const std::string &cardId, const std::string &chapterKey) {
    if (cardId.empty()) return;
    ui_note_local_playback_action();
    app_state_remember_played(cardId);
    g_app.nowPlayingId = cardId;
    g_app.nowPlayingTitle = app_state_title_for_id(cardId);
    g_app.nowPlayingChapterKey = chapterKey;
    g_app.isPlaying = true;
    ui_grid_update_now_playing();
    net_play_card(cardId, chapterKey);

    std::string dev = yotoGetDeviceName();
    std::string title = g_app.nowPlayingTitle.empty() ? "Card" : g_app.nowPlayingTitle;
    if (!dev.empty()) {
        ui_show_toast("Playing " + title + " on " + dev, false);
    } else {
        ui_show_toast("Playing " + title, false);
    }
}

static void blFadeExec(void *, int32_t v) {
    board_backlight_set((uint32_t)v);
}

static void fadeBacklightTo(uint32_t target) {
    uint32_t cur = board_backlight_get();
    if (cur == target) return;
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_exec_cb(&a, blFadeExec);
    lv_anim_set_values(&a, (int32_t)cur, (int32_t)target);
    lv_anim_set_duration(&a, 220);
    lv_anim_start(&a);
}

void ui_eval_bedtime_for_hour(int hour) {
    bool wantBedtime = g_app.bedtimeAutoEnabled &&
                       app_state_is_bedtime_hour(hour, g_app.bedtimeStartHour, g_app.bedtimeEndHour);
    if (wantBedtime && !s_bedtimeOverrideActive) {
        s_bedtimeOverrideActive = true;
        g_app.themeId = theme::kThemeBedtime;
        theme::set_theme(theme::kThemeBedtime);
        ui_grid_apply_theme();
        if (!board_screen_is_off() && !s_screenDimmed) {
            fadeBacklightTo(effectiveActiveBrightness());
        }
    } else if (!wantBedtime && s_bedtimeOverrideActive) {
        s_bedtimeOverrideActive = false;
        g_app.themeId = g_app.dayThemeId;
        theme::set_theme(g_app.dayThemeId);
        ui_grid_apply_theme();
        if (!board_screen_is_off() && !s_screenDimmed) {
            fadeBacklightTo(effectiveActiveBrightness());
        }
    }
}

static void tickBedtimeSchedule() {
    if (!g_app.bedtimeAutoEnabled && !s_bedtimeOverrideActive) return;
    if (!g_app.bedtimeAutoEnabled && s_bedtimeOverrideActive) {
        ui_eval_bedtime_for_hour(-1);
        return;
    }
    time_t now = time(nullptr);
    if (now < 1700000000) return;
    struct tm localTm = {};
    if (!localtime_r(&now, &localTm)) return;
    ui_eval_bedtime_for_hour(localTm.tm_hour);
}

static void tickIdleBacklight() {
    uint32_t activeBl = effectiveActiveBrightness();
    if (net_ota_in_progress()) {
        if (board_screen_is_off() || s_screenDimmed) {
            board_display_set_sleep(false);
            board_screen_set_off(false);
            s_screenDimmed = false;
            fadeBacklightTo(activeBl);
        }
        return;
    }

    uint64_t now = nowMs();
    uint64_t last = board_touch_last_activity_ms();
    uint64_t idle = (now > last) ? (now - last) : 0;

    if (idle >= IDLE_OFF_MS) {
        if (!board_screen_is_off()) {
            board_screen_set_off(true);
            s_screenDimmed = false;
            board_backlight_set(0);
            board_display_set_sleep(true);
        }
    } else if (idle >= IDLE_DIM_MS) {
        if (board_screen_is_off()) {
            board_display_set_sleep(false);
            board_screen_set_off(false);
        }
        if (!s_screenDimmed) {
            s_screenDimmed = true;
            uint32_t dim = std::min(activeBl, (uint32_t)BL_DIM_PERCENT);
            fadeBacklightTo(dim);
        }
    } else {
        if (board_screen_is_off() || s_screenDimmed) {
            board_display_set_sleep(false);
            board_screen_set_off(false);
            s_screenDimmed = false;
            fadeBacklightTo(activeBl);
        }
    }
}

static int nextPrefetchPage() {
    int total = app_state_max_page();
    auto pageNeedsCover = [&](int page) -> bool {
        int start = page * PAGE_SIZE;
        int end = std::min((int)g_app.visibleCardIdx.size(), start + PAGE_SIZE);
        for (int i = start; i < end; i++) {
            const CardMeta *c = app_state_visible_card(i);
            if (!c || c->id.empty()) continue;
            if (!cover_cache_has(c->id) && !cover_cache_is_no_cover(c->id)) {
                return true;
            }
        }
        return false;
    };

    static const int kOffsets[] = {0, 1, -1, 2, 3, 4};
    for (int d : kOffsets) {
        int p = g_app.currentPage + d;
        if (p >= 0 && p < total && pageNeedsCover(p)) return p;
    }
    return -1;
}

static void uiPollTimerCb(lv_timer_t *) {
    tickIdleBacklight();

    // Defer OTA rollback confirmation until both UI timer and netTask run healthy.
    if (!s_otaConfirmed && net_task_is_alive() && (nowMs() - s_uiStartMs >= OTA_CONFIRM_DELAY_MS)) {
        otaConfirmRunningApp();
        s_otaConfirmed = true;
    }

    // 0. USB provisioning setup overlay
    static bool s_setupShownByNet = false;
    if (net_needs_setup()) {
        s_setupShownByNet = true;
        ui_show_setup_overlay();
    } else if (s_setupShownByNet) {
        s_setupShownByNet = false;
        ui_hide_setup_overlay();
    }

    // 1. Auth pairing overlay state
    bool authActive = false;
    std::string authCode, authUri;
    if (net_get_auth_prompt(authActive, authCode, authUri)) {
        ui_show_auth_overlay(authCode, authUri);
    } else if (s_authOverlay) {
        ui_hide_auth_overlay();
    }

    // 2. Status & command error/toast updates
    std::string status;
    if (net_pop_status(status)) {
        ui_set_boot_splash_text(status.c_str());
        ui_grid_set_status(status.c_str());
    }

    NetToast toast;
    if (net_pop_toast(toast)) {
        ui_show_toast(toast.message, toast.isError);
        if (toast.refreshDeviceState && board_wifi_connected()) {
            net_fetch_device_state();
        }
    }

    // 3. Library manifest sync result & cover invalidations
    std::vector<std::string> invalidatedIds;
    if (net_pop_invalidated_covers(invalidatedIds)) {
        for (const std::string &id : invalidatedIds) {
            cover_cache_remove(id, ui_grid_detach_cover_dsc);
        }
    }

    bool manifestOk = false;
    std::vector<CardMeta> newCards;
    if (net_pop_manifest(manifestOk, newCards)) {
        if (manifestOk && !newCards.empty()) {
            app_state_replace_library(std::move(newCards));
            int targetPage = g_app.restorePage;
            g_app.restorePage = 0;
            ui_grid_apply_view(targetPage);
            ui_grid_set_status("Ready");
        } else {
            ui_grid_set_status(g_app.libraryCards.empty() ? "Sync failed" : "Offline cache");
        }
        ui_hide_boot_splash();
    }

    // 4. Page cover batch finished
    int readyPage = -1;
    if (net_pop_page_ready(readyPage)) {
        ui_grid_on_page_covers_ready(readyPage);
    }

    // 4b. On-demand Series/Authors/Home/Now-Playing cover batch update
    bool coversDone = false;
    if (net_pop_covers_ready(coversDone)) {
        ui_grid_on_covers_ready(coversDone);
    }

    // 5. Card detail metadata / 320px cover
    std::string detailId;
    YotoCardDetail detail;
    if (net_pop_detail(detailId, detail)) {
        ui_detail_on_metadata(detailId, detail);
    }

    std::string detailCoverId;
    uint8_t *detailPixels = nullptr;
    bool detailCoverOk = false;
    if (net_pop_detail_cover(detailCoverId, detailPixels, detailCoverOk)) {
        ui_detail_on_cover(detailCoverId, detailPixels, detailCoverOk);
    }

    // 6. Player devices & state
    bool devsOk = false;
    std::vector<YotoDevice> devs;
    if (net_pop_devices(devsOk, devs) && devsOk) {
        ui_modals_on_devices(devs);
        ui_grid_update_now_playing();
    }

    bool stOk = false;
    YotoDeviceState devState;
    if (net_pop_device_state(stOk, devState) && stOk) {
        if (devState.maxKnown) g_app.maxVolumeLimit = devState.maxVolumeLimit;
        g_app.maxVolumeKnown = devState.maxKnown;
        g_app.batteryLevel = devState.batteryLevel;
        g_app.deviceOnline = devState.online;

        // Avoid letting an in-flight pre-tap GET /status overwrite a just-issued local Play/Pause/Stop/Volume.
        bool recentLocal = (s_lastLocalActionMs > 0) && (nowMs() - s_lastLocalActionMs < 4000ULL);
        if (!recentLocal) {
            if (devState.currentVolume >= 0) {
                g_app.volume = std::max(0, std::min(g_app.maxVolumeLimit, devState.currentVolume));
            }
            if (!devState.activeCardId.empty()) {
                g_app.nowPlayingId = devState.activeCardId;
                g_app.nowPlayingTitle = app_state_title_for_id(devState.activeCardId);
            }
            if (!devState.activeChapterKey.empty()) {
                g_app.nowPlayingChapterKey = devState.activeChapterKey;
            }
            if (devState.playbackStatus == "playing") {
                g_app.isPlaying = true;
            } else if (devState.playbackStatus == "paused") {
                g_app.isPlaying = false;
            } else if (devState.playbackStatus == "stopped") {
                g_app.isPlaying = false;
                g_app.nowPlayingId.clear();
                g_app.nowPlayingTitle.clear();
                g_app.nowPlayingChapterKey.clear();
            }
        }
        ui_modals_on_device_state(devState);
        ui_grid_update_now_playing();
    }

    // 7. Background SD cache-fill completion
    int fillIdx = -1;
    bool fillSaved = false;
    if (net_pop_cache_fill(fillIdx, fillSaved)) {
        if (fillSaved) {
            ui_grid_on_covers_ready(false);
            if (!ui_grid_is_loading()) {
                ui_grid_set_status("Caching covers...");
            }
        }
    }

    // 7b. OTA firmware update status
    NetOtaStatus otaSt;
    if (net_pop_ota_status(otaSt)) {
        ui_modals_on_ota_status(otaSt);
    }

    // 8. Background page prefetch (current +- 1 page)
    uint32_t now = (uint32_t)nowMs();
    if (!net_ota_in_progress() && !g_app.libraryCards.empty() && !ui_grid_is_loading() && !ui_grid_has_pending_page() &&
        (now - s_lastPrefetchMs > 250)) {
        s_lastPrefetchMs = now;
        int p = nextPrefetchPage();
        if (p >= 0) {
            net_fetch_page(p);
        } else if (!g_app.nowPlayingId.empty() &&
                   !cover_cache_has(g_app.nowPlayingId) &&
                   !cover_cache_is_no_cover(g_app.nowPlayingId)) {
            net_fetch_covers({g_app.nowPlayingId});
        }
    }

    // 8b. Periodic live player-state poll (every 25s while awake)
    if (!net_ota_in_progress() && !g_app.libraryCards.empty() && !board_screen_is_off() && !s_screenDimmed &&
        board_wifi_connected() && !s_authOverlay && (now - s_lastDevPollMs > 25000)) {
        s_lastDevPollMs = now;
        net_fetch_device_state();
    }

    // 8c. Auto-bedtime schedule check (every 10s once SNTP clock is valid)
    if (now - s_lastBedtimeCheckMs > 10000) {
        s_lastBedtimeCheckMs = now;
        tickBedtimeSchedule();
    }
}

void ui_init() {
    lvgl_port_lock(0);

    s_uiStartMs = nowMs();
    s_otaConfirmed = false;
    s_bedtimeOverrideActive = false;
    s_screenDimmed = false;
    s_lastPrefetchMs = 0;
    s_lastDevPollMs = 0;
    s_lastBedtimeCheckMs = 0;
    s_lastLocalActionMs = 0;
    if (s_saveUiTimer) {
        lv_timer_delete(s_saveUiTimer);
        s_saveUiTimer = nullptr;
    }

    theme::set_theme(g_app.themeId);
    lv_obj_t *scr = lv_screen_active();
    ui_grid_create(scr);
    buildBootSplash(scr);

    // If SD already holds a cached library manifest, display it immediately so
    // kids can browse & tap offline right away while cloud sync runs in Core 0.
    std::string sig;
    std::vector<CardMeta> cachedCards;
    if (sdcache::loadManifest(sig, cachedCards) && !cachedCards.empty()) {
        app_state_replace_library(std::move(cachedCards));
        int targetPage = g_app.restorePage;
        g_app.restorePage = 0;
        ui_grid_apply_view(targetPage);
        ui_grid_set_status("Loading...");
        ui_hide_boot_splash();
        ESP_LOGI(TAG, "loaded %u cards from SD manifest immediately",
                 (unsigned)g_app.libraryCards.size());
    }

    lv_timer_create(uiPollTimerCb, 30, nullptr);
    lvgl_port_unlock();
}
