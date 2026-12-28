// app_main.cpp — yoto-touch on Elecrow CrowPanel Advanced 9" ESP32-P4 (V1.2).
// Boot order: NVS -> display+LVGL -> touch -> SD -> app state -> UI -> net task.
#include "nvs_flash.h"
#include "esp_log.h"

#include "app/app_state.h"
#include "app/device_config.h"
#include "board/board.h"
#include "net/net_task.h"
#include "net/ota_update.h"
#include "net/yoto_api.h"
#include "storage/sd_cache.h"
#include "ui/ui.h"

static const char *TAG = "app";

extern "C" void app_main(void) {
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ESP_ERROR_CHECK(nvs_flash_init());
    }

    ESP_ERROR_CHECK(board_display_init());
    if (board_touch_init() != ESP_OK) {
        ESP_LOGW(TAG, "touch init failed — UI will be display-only");
    }
    if (board_sd_mount() != ESP_OK) {
        ESP_LOGW(TAG, "SD mount failed — covers will not be cached");
    } else {
        sdcache::begin();
    }

    yotoApiInit();
    device_config_init();
    board_console_start();
    app_state_init();

    ui_init();
    board_backlight_set(g_app.brightness);

    net_task_start();
    // OTA rollback confirmation is deferred to ui.cpp until Core 1 + netTask run healthy.
    ESP_LOGI(TAG, "boot complete");
}
