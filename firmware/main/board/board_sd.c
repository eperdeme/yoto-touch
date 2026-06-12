// board_sd.c — microSD over SDMMC slot 0 (1-bit), VFS-FAT mount at /sdcard.
// Pins per Elecrow BSP Lesson08: CLK=43 CMD=44 D0=39, internal pullups, 10MHz.
#include "board.h"

#include "esp_vfs_fat.h"
#include "sdmmc_cmd.h"
#include "driver/sdmmc_host.h"
#include "esp_log.h"

static const char *TAG = "board_sd";

static sdmmc_card_t *s_card = NULL;
static bool s_mounted = false;

esp_err_t board_sd_mount(void) {
    if (s_mounted) return ESP_OK;

    esp_vfs_fat_sdmmc_mount_config_t mount_config = {
        .format_if_mount_failed = false,
        .max_files = 8,
        .allocation_unit_size = 16 * 1024,
    };

    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.slot = SDMMC_HOST_SLOT_0;
    host.max_freq_khz = 10000;

    sdmmc_slot_config_t slot_config = SDMMC_SLOT_CONFIG_DEFAULT();
    slot_config.clk = BOARD_SD_GPIO_CLK;
    slot_config.cmd = BOARD_SD_GPIO_CMD;
    slot_config.d0 = BOARD_SD_GPIO_D0;
    slot_config.width = 1;
    slot_config.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;

    esp_err_t err = esp_vfs_fat_sdmmc_mount(BOARD_SD_MOUNT_POINT, &host,
                                            &slot_config, &mount_config, &s_card);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "mount failed: %s", esp_err_to_name(err));
        return err;
    }
    s_mounted = true;
    sdmmc_card_print_info(stdout, s_card);
    return ESP_OK;
}

bool board_sd_mounted(void) {
    return s_mounted;
}
