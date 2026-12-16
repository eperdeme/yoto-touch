// board_touch.c — GT911 capacitive touch over I2C, registered as LVGL indev.
// Per Elecrow BSP Lesson05: I2C SDA=45 SCL=46, RST=40 INT=42; the GT911 ACKs
// at 0x5D or 0x14 depending on INT level at reset, so probe both.
#include "board.h"

#include <stdatomic.h>
#include "driver/i2c_master.h"
#include "esp_lcd_touch_gt911.h"
#include "esp_lcd_panel_io.h"
#include "esp_lvgl_port.h"
#include "esp_timer.h"
#include "esp_check.h"
#include "esp_log.h"

static const char *TAG = "board_touch";

static i2c_master_bus_handle_t s_i2c_bus = NULL;
static esp_lcd_touch_handle_t s_tp = NULL;
static esp_lcd_panel_io_handle_t s_tp_io = NULL;
static lv_indev_read_cb_t s_orig_read_cb = NULL;

static atomic_uint_fast64_t s_last_activity_ms = 0;
static atomic_bool s_screen_off = false;
static bool s_swallow_until_release = false;

static uint64_t now_ms(void) {
    return (uint64_t)(esp_timer_get_time() / 1000ULL);
}

uint64_t board_touch_last_activity_ms(void) {
    return (uint64_t)atomic_load(&s_last_activity_ms);
}

void board_touch_note_activity(void) {
    atomic_store(&s_last_activity_ms, now_ms());
}

bool board_screen_is_off(void) {
    return atomic_load(&s_screen_off);
}

void board_screen_set_off(bool off) {
    atomic_store(&s_screen_off, off);
}

// Wrap esp_lvgl_port's touch read callback so we can record interaction time
// and swallow the wake tap when the backlight is off (prevents kids from
// accidentally launching a card on a dark screen).
static void touch_read_wrapper(lv_indev_t *indev, lv_indev_data_t *data) {
    if (s_orig_read_cb) {
        s_orig_read_cb(indev, data);
    } else {
        data->state = LV_INDEV_STATE_RELEASED;
        return;
    }

    if (data->state == LV_INDEV_STATE_PRESSED) {
        atomic_store(&s_last_activity_ms, now_ms());
        if (atomic_load(&s_screen_off)) {
            s_swallow_until_release = true;
        }
        if (s_swallow_until_release) {
            data->state = LV_INDEV_STATE_RELEASED;
        }
    } else {
        s_swallow_until_release = false;
    }
}

esp_err_t board_touch_init(void) {
    atomic_store(&s_last_activity_ms, now_ms());

    i2c_master_bus_config_t bus_cfg = {
        .i2c_port = 0,
        .sda_io_num = BOARD_TOUCH_GPIO_SDA,
        .scl_io_num = BOARD_TOUCH_GPIO_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    ESP_RETURN_ON_ERROR(i2c_new_master_bus(&bus_cfg, &s_i2c_bus), TAG, "i2c bus");

    esp_lcd_panel_io_i2c_config_t io_cfg = ESP_LCD_TOUCH_IO_I2C_GT911_CONFIG();
    esp_lcd_touch_config_t tp_cfg = {
        .x_max = BOARD_LCD_H_RES,
        .y_max = BOARD_LCD_V_RES,
        .rst_gpio_num = BOARD_TOUCH_GPIO_RST,
        .int_gpio_num = BOARD_TOUCH_GPIO_INT,
        .levels = {
            .reset = 0,
            .interrupt = 0,
        },
        .flags = {
            .swap_xy = 0,
            .mirror_x = 0,
            .mirror_y = 0,
        },
    };

    esp_err_t err = esp_lcd_new_panel_io_i2c(s_i2c_bus, &io_cfg, &s_tp_io);
    if (err == ESP_OK) err = esp_lcd_touch_new_i2c_gt911(s_tp_io, &tp_cfg, &s_tp);
    if (err != ESP_OK) {
        // Backup address (INT high at reset).
        ESP_LOGW(TAG, "GT911 at 0x5D failed, trying 0x14");
        io_cfg.dev_addr = ESP_LCD_TOUCH_IO_I2C_GT911_ADDRESS_BACKUP;
        ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_i2c(s_i2c_bus, &io_cfg, &s_tp_io), TAG, "tp io");
        ESP_RETURN_ON_ERROR(esp_lcd_touch_new_i2c_gt911(s_tp_io, &tp_cfg, &s_tp), TAG, "gt911");
    }

    const lvgl_port_touch_cfg_t touch_cfg = {
        .disp = lv_display_get_default(),
        .handle = s_tp,
    };
    lv_indev_t *indev = lvgl_port_add_touch(&touch_cfg);
    if (!indev) {
        ESP_LOGE(TAG, "lvgl_port_add_touch failed");
        return ESP_FAIL;
    }

    lvgl_port_lock(0);
    s_orig_read_cb = lv_indev_get_read_cb(indev);
    lv_indev_set_read_cb(indev, touch_read_wrapper);
    lvgl_port_unlock();

    ESP_LOGI(TAG, "GT911 ready");
    return ESP_OK;
}
