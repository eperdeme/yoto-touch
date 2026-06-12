// ui_boot.cpp — bring-up status screen for the P4 port.
#include "ui_boot.h"

#include <cstdarg>
#include <cstdio>
#include <cstring>

#include "esp_lvgl_port.h"
#include "esp_heap_caps.h"
#include "lvgl.h"

static lv_obj_t *s_statusLabel = nullptr;
static lv_obj_t *s_authPanel = nullptr;
static lv_obj_t *s_authCode = nullptr;
static lv_obj_t *s_authUri = nullptr;
static lv_obj_t *s_coverImg = nullptr;
static uint8_t *s_coverBuf = nullptr;
static lv_image_dsc_t s_coverDsc;

void ui_init() {
    lvgl_port_lock(0);

    lv_obj_t *scr = lv_screen_active();
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x101418), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, LV_PART_MAIN);

    lv_obj_t *title = lv_label_create(scr);
    lv_label_set_text(title, "yoto-touch");
    lv_obj_set_style_text_font(title, &lv_font_montserrat_48, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(0xFFFFFF), 0);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 48);

    s_statusLabel = lv_label_create(scr);
    lv_label_set_text(s_statusLabel, "booting...");
    lv_obj_set_style_text_font(s_statusLabel, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(s_statusLabel, lv_color_hex(0x9ab0c4), 0);
    lv_obj_set_width(s_statusLabel, 900);
    lv_label_set_long_mode(s_statusLabel, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(s_statusLabel, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_statusLabel, LV_ALIGN_BOTTOM_MID, 0, -60);

    // Pairing panel (hidden until needed).
    s_authPanel = lv_obj_create(scr);
    lv_obj_set_size(s_authPanel, 700, 280);
    lv_obj_center(s_authPanel);
    lv_obj_set_style_radius(s_authPanel, 24, 0);
    lv_obj_set_style_bg_color(s_authPanel, lv_color_hex(0x1d2630), 0);
    lv_obj_set_style_border_width(s_authPanel, 0, 0);
    lv_obj_add_flag(s_authPanel, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *hint = lv_label_create(s_authPanel);
    lv_label_set_text(hint, "Pair this screen with your Yoto account:");
    lv_obj_set_style_text_font(hint, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(hint, lv_color_hex(0x9ab0c4), 0);
    lv_obj_align(hint, LV_ALIGN_TOP_MID, 0, 12);

    s_authCode = lv_label_create(s_authPanel);
    lv_label_set_text(s_authCode, "----");
    lv_obj_set_style_text_font(s_authCode, &lv_font_montserrat_48, 0);
    lv_obj_set_style_text_color(s_authCode, lv_color_hex(0xffd166), 0);
    lv_obj_align(s_authCode, LV_ALIGN_CENTER, 0, 0);

    s_authUri = lv_label_create(s_authPanel);
    lv_label_set_text(s_authUri, "");
    lv_obj_set_style_text_font(s_authUri, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(s_authUri, lv_color_hex(0xffffff), 0);
    lv_obj_align(s_authUri, LV_ALIGN_BOTTOM_MID, 0, -16);

    lvgl_port_unlock();
}

void ui_set_status(const char *fmt, ...) {
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);

    if (!s_statusLabel) return;
    lvgl_port_lock(0);
    lv_label_set_text(s_statusLabel, buf);
    lvgl_port_unlock();
}

void ui_show_auth(const char *userCode, const char *verificationUri) {
    if (!s_authPanel) return;
    lvgl_port_lock(0);
    lv_label_set_text(s_authCode, userCode ? userCode : "----");
    lv_label_set_text(s_authUri, verificationUri ? verificationUri : "");
    lv_obj_clear_flag(s_authPanel, LV_OBJ_FLAG_HIDDEN);
    lvgl_port_unlock();
}

void ui_hide_auth() {
    if (!s_authPanel) return;
    lvgl_port_lock(0);
    lv_obj_add_flag(s_authPanel, LV_OBJ_FLAG_HIDDEN);
    lvgl_port_unlock();
}

void ui_show_test_cover(const uint8_t *rgb565, int size) {
    if (!rgb565 || size <= 0) return;
    size_t bytes = (size_t)size * size * 2;

    lvgl_port_lock(0);
    if (s_coverBuf) heap_caps_free(s_coverBuf);
    s_coverBuf = (uint8_t *)heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_coverBuf) {
        lvgl_port_unlock();
        return;
    }
    memcpy(s_coverBuf, rgb565, bytes);

    memset(&s_coverDsc, 0, sizeof(s_coverDsc));
    s_coverDsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    s_coverDsc.header.cf = LV_COLOR_FORMAT_RGB565;
    s_coverDsc.header.w = size;
    s_coverDsc.header.h = size;
    s_coverDsc.header.stride = size * 2;
    s_coverDsc.data_size = bytes;
    s_coverDsc.data = s_coverBuf;

    if (!s_coverImg) {
        s_coverImg = lv_image_create(lv_screen_active());
        lv_obj_align(s_coverImg, LV_ALIGN_CENTER, 0, 40);
    }
    lv_image_set_src(s_coverImg, &s_coverDsc);
    lv_obj_invalidate(s_coverImg);
    lvgl_port_unlock();
}
