#pragma once
#include <stdio.h>
#include <stdlib.h>

typedef int esp_err_t;

#define ESP_OK                        0
#define ESP_FAIL                     -1
#define ESP_ERR_NO_MEM                0x101
#define ESP_ERR_INVALID_ARG           0x102
#define ESP_ERR_TIMEOUT               0x107
#define ESP_ERR_NVS_NOT_FOUND         0x1102
#define ESP_ERR_NVS_NO_FREE_PAGES     0x1104
#define ESP_ERR_NVS_NEW_VERSION_FOUND 0x1110

static inline const char *esp_err_to_name(esp_err_t code) {
    switch (code) {
    case ESP_OK: return "ESP_OK";
    case ESP_FAIL: return "ESP_FAIL";
    case ESP_ERR_TIMEOUT: return "ESP_ERR_TIMEOUT";
    case ESP_ERR_INVALID_ARG: return "ESP_ERR_INVALID_ARG";
    default: return "ESP_ERR";
    }
}

#define ESP_ERROR_CHECK(x) do { \
    esp_err_t rc__ = (x); \
    if (rc__ != ESP_OK) { \
        fprintf(stderr, "ESP_ERROR_CHECK failed: %d at %s:%d\n", rc__, __FILE__, __LINE__); \
        abort(); \
    } \
} while (0)
