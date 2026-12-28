// host_board.cpp — Implements firmware/main/board/board.h on host with an
// in-memory 1024x600 RGB565 LVGL display and virtual GT911 touch driver.
#include "host_board.h"
#include "host_runtime.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>
#include <sys/statvfs.h>

#include "board/board.h"
#include "esp_lvgl_port.h"
#include "lvgl.h"

namespace {

alignas(64) uint16_t s_fb[BOARD_LCD_H_RES * BOARD_LCD_V_RES] = {};
lv_display_t *s_disp = nullptr;
lv_indev_t *s_indev = nullptr;

std::atomic<uint32_t> s_brightness{0};
std::atomic<uint64_t> s_lastActivityMs{1000};
std::atomic<bool> s_screenOff{false};
std::atomic<bool> s_displaySleeping{false};
bool s_swallowUntilRelease = false;

bool s_touchDown = false;
int s_touchX = 0;
int s_touchY = 0;

std::string s_sdRoot = "/tmp/yoto_emu_sd";
bool s_sdMounted = true;

std::atomic<bool> s_wifiConnected{true};
std::string s_wifiIp = "192.168.1.42";

void host_disp_flush(lv_display_t *disp, const lv_area_t *, uint8_t *) {
    // In LV_DISPLAY_RENDER_MODE_DIRECT with buf1 = s_fb, LVGL renders
    // directly into s_fb in-place.
    lv_display_flush_ready(disp);
}

// Mirrors firmware/main/board/board_touch.c wake-touch swallowing behavior.
void host_touch_read(lv_indev_t *, lv_indev_data_t *data) {
    if (s_touchDown) {
        s_lastActivityMs.store(host_clock_ms());
        data->point.x = (int32_t)std::max(0, std::min(BOARD_LCD_H_RES - 1, s_touchX));
        data->point.y = (int32_t)std::max(0, std::min(BOARD_LCD_V_RES - 1, s_touchY));
        if (s_screenOff.load()) {
            s_swallowUntilRelease = true;
        }
        data->state = s_swallowUntilRelease ? LV_INDEV_STATE_RELEASED : LV_INDEV_STATE_PRESSED;
    } else {
        s_swallowUntilRelease = false;
        data->state = LV_INDEV_STATE_RELEASED;
    }
}

}  // namespace

void host_board_init() {
    s_brightness.store(0);
    s_screenOff.store(false);
    s_displaySleeping.store(false);
    s_swallowUntilRelease = false;
    s_touchDown = false;
    s_lastActivityMs.store(host_clock_ms());
    memset(s_fb, 0, sizeof(s_fb));

    ESP_ERROR_CHECK(board_display_init());
    ESP_ERROR_CHECK(board_touch_init());
    board_sd_mount();
}

void host_board_deinit() {
    lvgl_port_lock(0);
    if (s_indev) { lv_indev_delete(s_indev); s_indev = nullptr; }
    if (s_disp)  { lv_display_delete(s_disp); s_disp = nullptr; }
    lv_deinit();
    lvgl_port_unlock();
}

void host_sd_set_root(const std::string &path) {
    s_sdRoot = path;
}

void host_sd_set_mounted(bool mounted) {
    s_sdMounted = mounted;
}

void host_wifi_set_connected(bool connected) {
    s_wifiConnected.store(connected);
}

void host_wifi_set_ip(const std::string &ip) {
    s_wifiIp = ip;
}

void host_step_ms(uint32_t total_ms, uint32_t step_ms) {
    uint32_t elapsed = 0;
    while (elapsed < total_ms) {
        uint32_t dt = std::min(step_ms, total_ms - elapsed);
        host_clock_advance_ms(dt);
        lvgl_port_lock(0);
        lv_tick_inc(dt);
        lv_timer_handler();
        lvgl_port_unlock();
        elapsed += dt;
    }
}

void host_touch_tap(int x, int y, uint32_t hold_ms) {
    s_touchX = x;
    s_touchY = y;
    s_touchDown = true;
    host_step_ms(hold_ms, 10);
    s_touchDown = false;
    host_step_ms(40, 10);
}

void host_touch_long_press(int x, int y, uint32_t hold_ms) {
    host_touch_tap(x, y, hold_ms);
}

void host_touch_swipe(int x0, int y0, int x1, int y1, uint32_t duration_ms) {
    const int steps = 8;
    uint32_t per = std::max(10u, duration_ms / (uint32_t)steps);
    s_touchDown = true;
    for (int i = 0; i <= steps; i++) {
        s_touchX = x0 + (x1 - x0) * i / steps;
        s_touchY = y0 + (y1 - y0) * i / steps;
        host_step_ms(per, 10);
    }
    s_touchDown = false;
    host_step_ms(50, 10);
}

const uint16_t *host_fb_data() {
    return s_fb;
}

bool host_display_is_sleeping() {
    return s_displaySleeping.load();
}

bool host_save_ppm(const std::string &path) {
    FILE *f = fopen(path.c_str(), "wb");
    if (!f) return false;
    fprintf(f, "P6\n%d %d\n255\n", BOARD_LCD_H_RES, BOARD_LCD_V_RES);
    std::string row(BOARD_LCD_H_RES * 3, '\0');
    bool off = s_brightness.load() == 0;
    for (int y = 0; y < BOARD_LCD_V_RES; y++) {
        for (int x = 0; x < BOARD_LCD_H_RES; x++) {
            uint16_t px = off ? 0 : s_fb[y * BOARD_LCD_H_RES + x];
            uint8_t r5 = (uint8_t)((px >> 11) & 0x1F);
            uint8_t g6 = (uint8_t)((px >> 5) & 0x3F);
            uint8_t b5 = (uint8_t)(px & 0x1F);
            row[x * 3 + 0] = (char)((r5 * 255 + 15) / 31);
            row[x * 3 + 1] = (char)((g6 * 255 + 31) / 63);
            row[x * 3 + 2] = (char)((b5 * 255 + 15) / 31);
        }
        fwrite(row.data(), 1, row.size(), f);
    }
    fclose(f);
    return true;
}

// ---------- C API implementation of board.h ----------

extern "C" {

esp_err_t board_display_init(void) {
    lvgl_port_lock(0);
    if (!lv_is_initialized()) lv_init();
    s_disp = lv_display_create(BOARD_LCD_H_RES, BOARD_LCD_V_RES);
    lv_display_set_buffers(s_disp, s_fb, nullptr, sizeof(s_fb), LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_set_flush_cb(s_disp, host_disp_flush);
    lvgl_port_unlock();
    return ESP_OK;
}

esp_err_t board_display_set_sleep(bool sleep) {
    s_displaySleeping.store(sleep);
    return ESP_OK;
}

esp_err_t board_backlight_set(uint32_t brightness) {
    if (brightness > 100) brightness = 100;
    s_brightness.store(brightness);
    return ESP_OK;
}

uint32_t board_backlight_get(void) {
    return s_brightness.load();
}

esp_err_t board_touch_init(void) {
    lvgl_port_lock(0);
    s_indev = lv_indev_create();
    lv_indev_set_type(s_indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(s_indev, host_touch_read);
    lvgl_port_unlock();
    return ESP_OK;
}

uint64_t board_touch_last_activity_ms(void) {
    return s_lastActivityMs.load();
}

void board_touch_note_activity(void) {
    s_lastActivityMs.store(host_clock_ms());
}

bool board_screen_is_off(void) {
    return s_screenOff.load();
}

void board_screen_set_off(bool off) {
    s_screenOff.store(off);
}

esp_err_t board_sd_mount(void) {
    return s_sdMounted ? ESP_OK : ESP_FAIL;
}

bool board_sd_mounted(void) {
    return s_sdMounted;
}

const char *board_sd_mount_point(void) {
    return s_sdRoot.c_str();
}

bool board_sd_space(uint64_t *total_mb, uint64_t *free_mb) {
    if (!s_sdMounted) return false;
    struct statvfs st = {};
    if (statvfs(s_sdRoot.c_str(), &st) != 0) {
        if (total_mb) *total_mb = 32768;
        if (free_mb) *free_mb = 28000;
        return true;
    }
    uint64_t total = (uint64_t)st.f_blocks * st.f_frsize;
    uint64_t avail = (uint64_t)st.f_bavail * st.f_frsize;
    if (total_mb) *total_mb = total / (1024ULL * 1024ULL);
    if (free_mb)  *free_mb  = avail / (1024ULL * 1024ULL);
    return true;
}

esp_err_t board_wifi_connect(const char *, const char *, int) {
    return s_wifiConnected.load() ? ESP_OK : ESP_ERR_TIMEOUT;
}

bool board_wifi_connected(void) {
    return s_wifiConnected.load();
}

void board_wifi_ip(char *buf, size_t len) {
    if (!buf || len == 0) return;
    snprintf(buf, len, "%s", s_wifiConnected.load() ? s_wifiIp.c_str() : "");
}

int board_wifi_rssi(void) {
    return s_wifiConnected.load() ? -52 : 0;
}

void board_sntp_start(void) {}
void board_console_start(void) {}

}  // extern "C"
