#pragma once
// Host board controls: LVGL virtual display, touch injection, SD root, WiFi toggle,
// and framebuffer PPM export.

#include <cstdint>
#include <string>

void host_board_init();
void host_board_deinit();

// SD mount point configuration for tests.
void host_sd_set_root(const std::string &path);
void host_sd_set_mounted(bool mounted);

// WiFi toggle for online/offline testing.
void host_wifi_set_connected(bool connected);
void host_wifi_set_ip(const std::string &ip);

// Advance LVGL ticks and run lv_timer_handler() in `step_ms` increments.
void host_step_ms(uint32_t total_ms, uint32_t step_ms = 10);

// Touch injection (coordinates in 1024x600 screen space).
void host_touch_tap(int x, int y, uint32_t hold_ms = 50);
void host_touch_long_press(int x, int y, uint32_t hold_ms = 650);
void host_touch_swipe(int x0, int y0, int x1, int y1, uint32_t duration_ms = 220);

// Raw 1024x600 RGB565 framebuffer access and PPM writer.
const uint16_t *host_fb_data();
bool host_save_ppm(const std::string &path);

// Virtual panel sleep state.
bool host_display_is_sleeping();
