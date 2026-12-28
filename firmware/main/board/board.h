#pragma once
// Board layer for the Elecrow CrowPanel Advanced 9" ESP32-P4 HMI (V1.2).
// Pin map and init sequences verified against the Elecrow BSP
// (example/V1.2/idf-code, Lessons 05/07/08/17).

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

// ---- Panel: EK79007 over MIPI-DSI, 1024x600 RGB565 ----
#define BOARD_LCD_H_RES        1024
#define BOARD_LCD_V_RES        600
#define BOARD_LCD_GPIO_BLIGHT  31     // LEDC PWM backlight enable
#define BOARD_BLIGHT_PWM_HZ    30000

// ---- GT911 touch on I2C ----
#define BOARD_TOUCH_GPIO_SDA   45
#define BOARD_TOUCH_GPIO_SCL   46
#define BOARD_TOUCH_GPIO_RST   40
#define BOARD_TOUCH_GPIO_INT   42

// ---- microSD on SDMMC slot 0 (1-bit) ----
#define BOARD_SD_GPIO_CLK      43
#define BOARD_SD_GPIO_CMD      44
#define BOARD_SD_GPIO_D0       39
#define BOARD_SD_MOUNT_POINT   "/sdcard"

// Display + LVGL. Must be called once before any UI code. Registers the
// lvgl_port task; use lvgl_port_lock()/unlock() around all LVGL calls.
esp_err_t board_display_init(void);

// Put the LCD panel to sleep (true) or wake it (false) during idle-off.
esp_err_t board_display_set_sleep(bool sleep);

// Backlight brightness 0..100 (0 = off). Safe before/after display init.
esp_err_t board_backlight_set(uint32_t brightness);
uint32_t board_backlight_get(void);

// GT911 touch; requires board_display_init() first (registers LVGL indev).
esp_err_t board_touch_init(void);

// Activity / idle-wake tracking (thread-safe). When screen_is_off is true,
// the next touch wakes activity without passing the press through to LVGL
// widgets until the finger is released.
uint64_t board_touch_last_activity_ms(void);
void board_touch_note_activity(void);
bool board_screen_is_off(void);
void board_screen_set_off(bool off);

// Mount the microSD at /sdcard. Returns ESP_OK if mounted.
esp_err_t board_sd_mount(void);
bool board_sd_mounted(void);
const char *board_sd_mount_point(void);
bool board_sd_space(uint64_t *total_mb, uint64_t *free_mb);

// WiFi station over ESP-Hosted (C6). Blocks until initial got-IP or timeout,
// and keeps reconnecting automatically in the background afterwards.
esp_err_t board_wifi_connect(const char *ssid, const char *password, int timeout_ms);
bool board_wifi_connected(void);
void board_wifi_ip(char *buf, size_t len);
int board_wifi_rssi(void);

// SNTP: begins time sync (non-blocking). time() becomes valid once synced.
void board_sntp_start(void);

// Start background USB serial console for Web Serial setup (YOTO PING/SET/REBOOT).
void board_console_start(void);

#ifdef __cplusplus
}
#endif
