#pragma once
#include <stdio.h>
#include <stdlib.h>

static inline bool host_log_enabled(void) {
    static int enabled = -1;
    if (enabled < 0) {
        const char *v = getenv("YOTO_EMU_LOG");
        enabled = (v && v[0] == '1') ? 1 : 0;
    }
    return enabled == 1;
}

#define ESP_LOGE(tag, fmt, ...) do { if (host_log_enabled()) fprintf(stderr, "E (%s): " fmt "\n", tag, ##__VA_ARGS__); } while (0)
#define ESP_LOGW(tag, fmt, ...) do { if (host_log_enabled()) fprintf(stderr, "W (%s): " fmt "\n", tag, ##__VA_ARGS__); } while (0)
#define ESP_LOGI(tag, fmt, ...) do { if (host_log_enabled()) fprintf(stderr, "I (%s): " fmt "\n", tag, ##__VA_ARGS__); } while (0)
#define ESP_LOGD(tag, fmt, ...) do { (void)(tag); } while (0)
