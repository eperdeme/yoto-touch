// board_display.c — EK79007 MIPI-DSI panel + LVGL port bring-up.
// Init sequence based on the Elecrow BSP (Lesson07 bsp_illuminate.c):
// LDO ch3=2500mV (MIPI PHY) + ch4=3300mV, DSI 2 lanes @900Mbps, DPI 51MHz
// RGB565, then esp_lvgl_port with double-buffer in PSRAM.
#include "board.h"

#include "esp_ldo_regulator.h"
#include "esp_lcd_ek79007.h"
#include "esp_lcd_mipi_dsi.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_io.h"
#include "esp_lvgl_port.h"
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "esp_check.h"
#include "esp_log.h"

static const char *TAG = "board_display";

static esp_lcd_panel_handle_t s_panel = NULL;
static esp_lcd_dsi_bus_handle_t s_dsi_bus = NULL;
static esp_lcd_panel_io_handle_t s_dbi_io = NULL;
static lv_display_t *s_disp = NULL;
static uint32_t s_brightness = 0;
static bool s_sleeping = false;

static esp_err_t blight_init(void) {
    const gpio_config_t gpio_cfg = {
        .pin_bit_mask = (1ULL << BOARD_LCD_GPIO_BLIGHT),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = false,
        .pull_down_en = false,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&gpio_cfg), TAG, "bl gpio");

    const ledc_timer_config_t timer_cfg = {
        .clk_cfg = LEDC_USE_PLL_DIV_CLK,
        .duty_resolution = LEDC_TIMER_11_BIT,
        .freq_hz = BOARD_BLIGHT_PWM_HZ,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .timer_num = LEDC_TIMER_0,
    };
    const ledc_channel_config_t chan_cfg = {
        .gpio_num = BOARD_LCD_GPIO_BLIGHT,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = LEDC_CHANNEL_0,
        .intr_type = LEDC_INTR_DISABLE,
        .timer_sel = LEDC_TIMER_0,
        .duty = 0,
        .hpoint = 0,
    };
    ESP_RETURN_ON_ERROR(ledc_timer_config(&timer_cfg), TAG, "ledc timer");
    ESP_RETURN_ON_ERROR(ledc_channel_config(&chan_cfg), TAG, "ledc chan");
    return ESP_OK;
}

esp_err_t board_backlight_set(uint32_t brightness) {
    if (brightness > 100) brightness = 100;
    s_brightness = brightness;
    // Elecrow's duty curve: 11-bit timer (2048 max). At 100%, drive 2048 for
    // true continuous DC high on the MT9201 EN pin instead of a ~200ns off-pulse.
    uint32_t duty = (brightness >= 100) ? (1U << 11)
                                        : (brightness ? (brightness * 18 + 200) : 0);
    esp_err_t err = ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, duty);
    if (err != ESP_OK) return err;
    return ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
}

uint32_t board_backlight_get(void) {
    return s_brightness;
}

esp_err_t board_display_set_sleep(bool sleep) {
    if (!s_panel || sleep == s_sleeping) return ESP_OK;
    esp_err_t err = esp_lcd_panel_disp_on_off(s_panel, !sleep);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "panel sleep(%d) failed: %s", sleep ? 1 : 0, esp_err_to_name(err));
        return err;
    }
    s_sleeping = sleep;
    return ESP_OK;
}

static esp_err_t panel_init(void) {
    // MIPI DSI PHY power rails (per Elecrow BSP).
    static esp_ldo_channel_handle_t ldo3 = NULL, ldo4 = NULL;
    esp_ldo_channel_config_t ldo3_cfg = { .chan_id = 3, .voltage_mv = 2500 };
    esp_ldo_channel_config_t ldo4_cfg = { .chan_id = 4, .voltage_mv = 3300 };
    ESP_RETURN_ON_ERROR(esp_ldo_acquire_channel(&ldo3_cfg, &ldo3), TAG, "ldo3");
    ESP_RETURN_ON_ERROR(esp_ldo_acquire_channel(&ldo4_cfg, &ldo4), TAG, "ldo4");

    esp_lcd_dsi_bus_config_t bus_config = {
        .bus_id = 0,
        .num_data_lanes = 2,
        .phy_clk_src = MIPI_DSI_PHY_CLK_SRC_DEFAULT,
        .lane_bit_rate_mbps = 900,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_dsi_bus(&bus_config, &s_dsi_bus), TAG, "dsi bus");

    esp_lcd_dbi_io_config_t dbi_config = {
        .virtual_channel = 0,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_dbi(s_dsi_bus, &dbi_config, &s_dbi_io), TAG, "dbi io");

    const esp_lcd_dpi_panel_config_t dpi_config = {
        .dpi_clk_src = MIPI_DSI_DPI_CLK_SRC_DEFAULT,
        .dpi_clock_freq_mhz = 51,
        .virtual_channel = 0,
        .pixel_format = LCD_COLOR_PIXEL_FORMAT_RGB565,
        .num_fbs = 1,
        .video_timing = {
            .h_size = BOARD_LCD_H_RES,
            .v_size = BOARD_LCD_V_RES,
            .hsync_back_porch = 160,
            .hsync_pulse_width = 70,
            .hsync_front_porch = 160,
            .vsync_back_porch = 23,
            .vsync_pulse_width = 10,
            .vsync_front_porch = 12,
        },
        .flags.use_dma2d = true,
    };

    ek79007_vendor_config_t vendor_config = {
        .mipi_config = {
            .dsi_bus = s_dsi_bus,
            .dpi_config = &dpi_config,
        },
    };
    const esp_lcd_panel_dev_config_t panel_config = {
        .reset_gpio_num = -1,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = 16,
        .vendor_config = &vendor_config,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_ek79007(s_dbi_io, &panel_config, &s_panel), TAG, "panel");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_reset(s_panel), TAG, "reset");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_init(s_panel), TAG, "init");
    return ESP_OK;
}

static esp_err_t lvgl_init(void) {
    const lvgl_port_cfg_t lvgl_cfg = {
        .task_priority = configMAX_PRIORITIES - 4,
        .task_stack = 24576,
        .task_affinity = 1,        // UI on core 1; net task lives on core 0
        .task_max_sleep_ms = 10,
        .timer_period_ms = 5,
    };
    ESP_RETURN_ON_ERROR(lvgl_port_init(&lvgl_cfg), TAG, "lvgl port");

    // buffer_size is in PIXELS (not bytes). Full-screen double-buffered in
    // 32MB PSRAM gives tear-free dirty-rect DMA2D copies.
    const lvgl_port_display_cfg_t disp_cfg = {
        .io_handle = s_dbi_io,
        .panel_handle = s_panel,
        .control_handle = s_panel,
        .buffer_size = BOARD_LCD_H_RES * BOARD_LCD_V_RES,
        .double_buffer = true,
        .hres = BOARD_LCD_H_RES,
        .vres = BOARD_LCD_V_RES,
        .monochrome = false,
        .color_format = LV_COLOR_FORMAT_RGB565,
        .rotation = { .swap_xy = false, .mirror_x = false, .mirror_y = false },
        .flags = {
            .buff_dma = false,
            .buff_spiram = true,
            .sw_rotate = false,
            .swap_bytes = false,
            .full_refresh = false,
            .direct_mode = false,
        },
    };
    const lvgl_port_display_dsi_cfg_t dsi_cfg = {
        .flags = { .avoid_tearing = false },
    };
    s_disp = lvgl_port_add_disp_dsi(&disp_cfg, &dsi_cfg);
    if (!s_disp) {
        ESP_LOGE(TAG, "lvgl_port_add_disp_dsi failed");
        return ESP_FAIL;
    }
    return ESP_OK;
}

esp_err_t board_display_init(void) {
    ESP_RETURN_ON_ERROR(blight_init(), TAG, "backlight");
    ESP_RETURN_ON_ERROR(panel_init(), TAG, "panel");
    ESP_RETURN_ON_ERROR(lvgl_init(), TAG, "lvgl");
    board_backlight_set(0);
    ESP_LOGI(TAG, "display ready: %dx%d", BOARD_LCD_H_RES, BOARD_LCD_V_RES);
    return ESP_OK;
}
