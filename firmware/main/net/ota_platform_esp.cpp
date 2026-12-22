// ota_platform_esp.cpp — ESP-IDF esp_https_ota backend with sequential flash
// erase and bootloader rollback confirmation.
#include "ota_update.h"

#include <algorithm>
#include <cstdio>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_app_format.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_https_ota.h"
#include "esp_log.h"
#include "esp_ota_ops.h"

static const char *TAG = "ota";

void ota_platform_confirm_app() {
    const esp_partition_t *running = esp_ota_get_running_partition();
    if (!running) return;

    esp_ota_img_states_t state = ESP_OTA_IMG_UNDEFINED;
    if (esp_ota_get_state_partition(running, &state) == ESP_OK &&
        state == ESP_OTA_IMG_PENDING_VERIFY) {
        esp_err_t err = esp_ota_mark_app_valid_cancel_rollback();
        if (err == ESP_OK) {
            ESP_LOGI(TAG, "confirmed running OTA partition %s (rollback cancelled)", running->label);
        } else {
            ESP_LOGE(TAG, "failed to confirm OTA partition %s: %s",
                     running->label, esp_err_to_name(err));
        }
    }
}

OtaPartitionInfo ota_platform_partition_info() {
    OtaPartitionInfo info;
    const esp_partition_t *running = esp_ota_get_running_partition();
    if (!running) {
        info.runningLabel = "unknown";
        info.stateLabel = "n/a";
        return info;
    }

    info.runningLabel = running->label;
    esp_ota_img_states_t state = ESP_OTA_IMG_UNDEFINED;
    if (esp_ota_get_state_partition(running, &state) == ESP_OK) {
        switch (state) {
        case ESP_OTA_IMG_VALID:
            info.stateLabel = "valid";
            break;
        case ESP_OTA_IMG_PENDING_VERIFY:
            info.stateLabel = "pending";
            info.pendingVerify = true;
            break;
        case ESP_OTA_IMG_NEW:
            info.stateLabel = "new";
            break;
        default:
            info.stateLabel = "n/a";
            break;
        }
    } else {
        info.stateLabel = "n/a";
    }
    return info;
}

bool ota_platform_flash(const std::string &firmwareUrl, const OtaProgressCb &onProgress,
                        std::string &outError) {
    outError.clear();

    esp_http_client_config_t httpCfg = {};
    httpCfg.url = firmwareUrl.c_str();
    httpCfg.crt_bundle_attach = esp_crt_bundle_attach;
    httpCfg.timeout_ms = 20000;
    httpCfg.buffer_size = 4096;
    httpCfg.buffer_size_tx = 2048;
    httpCfg.keep_alive_enable = true;
    httpCfg.disable_auto_redirect = false;
    httpCfg.max_redirection_count = 5;

    esp_https_ota_config_t otaCfg = {};
    otaCfg.http_config = &httpCfg;
    // Sequential sector erase avoids multi-second flash cache stalls that freeze MIPI-DSI/LVGL.
    otaCfg.bulk_flash_erase = false;

    ESP_LOGI(TAG, "starting HTTPS OTA from %s", firmwareUrl.c_str());

    esp_https_ota_handle_t handle = nullptr;
    esp_err_t err = esp_https_ota_begin(&otaCfg, &handle);
    if (err != ESP_OK) {
        outError = std::string("OTA begin failed: ") + esp_err_to_name(err);
        ESP_LOGE(TAG, "%s", outError.c_str());
        return false;
    }

    esp_app_desc_t newAppInfo = {};
    if (esp_https_ota_get_img_desc(handle, &newAppInfo) == ESP_OK) {
        ESP_LOGI(TAG, "incoming firmware: %s (IDF %s)", newAppInfo.version, newAppInfo.idf_ver);
    }

    int lastReportedPct = -2;
    uint32_t lastReportedBytes = 0;

    while (true) {
        err = esp_https_ota_perform(handle);
        if (err != ESP_ERR_HTTPS_OTA_IN_PROGRESS) break;

        int readLen = esp_https_ota_get_image_len_read(handle);
        int totalLen = esp_https_ota_get_image_size(handle);
        uint32_t readU = (readLen > 0) ? (uint32_t)readLen : 0u;
        uint32_t totalU = (totalLen > 0) ? (uint32_t)totalLen : 0u;

        bool shouldReport = false;
        int pct = -1;
        if (totalU > 0) {
            pct = std::min(99, (int)(((uint64_t)readU * 100ULL) / totalU));
            if (lastReportedPct < 0 || pct >= lastReportedPct + 2) {
                shouldReport = true;
            }
        } else {
            if (readU >= lastReportedBytes + 65536u || lastReportedBytes == 0) {
                shouldReport = true;
            }
        }

        if (shouldReport) {
            lastReportedPct = pct;
            lastReportedBytes = readU;
            if (onProgress) onProgress(pct, readU, totalU);
            vTaskDelay(1);  // Give Core 1 LVGL breathing room between flash writes.
        }
    }

    if (err != ESP_OK) {
        outError = std::string("OTA download failed: ") + esp_err_to_name(err);
        ESP_LOGE(TAG, "%s", outError.c_str());
        esp_https_ota_abort(handle);
        return false;
    }

    if (!esp_https_ota_is_complete_data_received(handle)) {
        outError = "OTA image incomplete";
        ESP_LOGE(TAG, "%s", outError.c_str());
        esp_https_ota_abort(handle);
        return false;
    }

    int finalRead = esp_https_ota_get_image_len_read(handle);
    int finalTotal = esp_https_ota_get_image_size(handle);
    uint32_t finalReadU = (finalRead > 0) ? (uint32_t)finalRead : 0u;
    uint32_t finalTotalU = (finalTotal > 0) ? (uint32_t)finalTotal : finalReadU;

    if (onProgress) onProgress(100, finalReadU, finalTotalU);
    vTaskDelay(pdMS_TO_TICKS(50));  // Let Core 1's 30 ms LVGL timer render "Verifying firmware...".

    err = esp_https_ota_finish(handle);
    if (err != ESP_OK) {
        if (err == ESP_ERR_OTA_VALIDATE_FAILED) {
            outError = "Firmware verification failed";
        } else {
            outError = std::string("OTA finish failed: ") + esp_err_to_name(err);
        }
        ESP_LOGE(TAG, "%s", outError.c_str());
        return false;
    }

    ESP_LOGI(TAG, "OTA complete (%u bytes)", (unsigned)finalReadU);
    return true;
}
