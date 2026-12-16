// board_sd.c — microSD over SDMMC slot 0 (1-bit), VFS-FAT mount at /sdcard.
// Pins per Elecrow BSP Lesson08: CLK=43 CMD=44 D0=39, internal pullups.
// Tries 20MHz (SDMMC_FREQ_DEFAULT) first for faster cover reads, falling back
// to 10MHz if the card requires a lower clock.
#include "board.h"

#include "esp_vfs_fat.h"
#include "sdmmc_cmd.h"
#include "driver/sdmmc_host.h"
#include "esp_log.h"

static const char *TAG = "board_sd";

static sdmmc_card_t *s_card = NULL;
static bool s_mounted = false;

static esp_err_t try_mount_freq(int freq_khz) {
    esp_vfs_fat_sdmmc_mount_config_t mount_config = {
        .format_if_mount_failed = false,
        .max_files = 8,
        .allocation_unit_size = 16 * 1024,
    };

    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.slot = SDMMC_HOST_SLOT_0;
    host.max_freq_khz = freq_khz;

    sdmmc_slot_config_t slot_config = SDMMC_SLOT_CONFIG_DEFAULT();
    slot_config.clk = BOARD_SD_GPIO_CLK;
    slot_config.cmd = BOARD_SD_GPIO_CMD;
    slot_config.d0 = BOARD_SD_GPIO_D0;
    slot_config.width = 1;
    slot_config.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;

    return esp_vfs_fat_sdmmc_mount(BOARD_SD_MOUNT_POINT, &host,
                                   &slot_config, &mount_config, &s_card);
}

esp_err_t board_sd_mount(void) {
    if (s_mounted) return ESP_OK;

    esp_err_t err = try_mount_freq(SDMMC_FREQ_DEFAULT);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "20MHz mount failed (%s), retrying at 10MHz", esp_err_to_name(err));
        err = try_mount_freq(10000);
    }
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

const char *board_sd_mount_point(void) {
    return BOARD_SD_MOUNT_POINT;
}

bool board_sd_space(uint64_t *total_mb, uint64_t *free_mb) {
    if (!s_mounted) return false;
    uint64_t total_bytes = 0, free_bytes = 0;
    if (esp_vfs_fat_info(BOARD_SD_MOUNT_POINT, &total_bytes, &free_bytes) != ESP_OK) {
        return false;
    }
    if (total_mb) *total_mb = total_bytes / (1024ULL * 1024ULL);
    if (free_mb) *free_mb = free_bytes / (1024ULL * 1024ULL);
    return true;
}
