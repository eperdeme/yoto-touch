// board_wifi.c — WiFi station over ESP-Hosted (onboard ESP32-C6 co-processor).
// With esp_wifi_remote, the standard esp_wifi station API works unchanged; the
// transport (SDIO to the C6) is configured via sdkconfig.defaults.
// Keeps reconnecting indefinitely with exponential backoff (capped at 30s) so
// transient router drops never strand the device offline.
#include "board.h"

#include <stdio.h>
#include <string.h>
#include <stdatomic.h>
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_timer.h"
#include "esp_log.h"

static const char *TAG = "board_wifi";

static EventGroupHandle_t s_wifi_events = NULL;
#define WIFI_CONNECTED_BIT BIT0

static atomic_bool s_connected = false;
static uint32_t s_backoff_ms = 1000;
static esp_timer_handle_t s_reconnect_timer = NULL;
static char s_ip_str[20] = "";
static portMUX_TYPE s_ip_mux = portMUX_INITIALIZER_UNLOCKED;

static void reconnect_timer_cb(void *arg) {
    (void)arg;
    ESP_LOGI(TAG, "reconnecting WiFi...");
    esp_wifi_connect();
}

static void schedule_reconnect(void) {
    if (!s_reconnect_timer) {
        const esp_timer_create_args_t args = {
            .callback = reconnect_timer_cb,
            .name = "wifi_reconn",
        };
        if (esp_timer_create(&args, &s_reconnect_timer) != ESP_OK) {
            esp_wifi_connect();
            return;
        }
    }
    esp_timer_stop(s_reconnect_timer);
    uint32_t delay = s_backoff_ms;
    s_backoff_ms = (s_backoff_ms < 30000) ? (s_backoff_ms * 2) : 30000;
    if (s_backoff_ms > 30000) s_backoff_ms = 30000;
    ESP_LOGW(TAG, "disconnected, retry in %u ms", (unsigned)delay);
    esp_timer_start_once(s_reconnect_timer, (uint64_t)delay * 1000ULL);
}

static void wifi_event_handler(void *arg, esp_event_base_t base, int32_t id, void *data) {
    (void)arg;
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        atomic_store(&s_connected, false);
        taskENTER_CRITICAL(&s_ip_mux);
        s_ip_str[0] = '\0';
        taskEXIT_CRITICAL(&s_ip_mux);
        xEventGroupClearBits(s_wifi_events, WIFI_CONNECTED_BIT);
        schedule_reconnect();
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *event = (ip_event_got_ip_t *)data;
        taskENTER_CRITICAL(&s_ip_mux);
        snprintf(s_ip_str, sizeof(s_ip_str), IPSTR, IP2STR(&event->ip_info.ip));
        taskEXIT_CRITICAL(&s_ip_mux);
        ESP_LOGI(TAG, "got ip: %s", s_ip_str);
        s_backoff_ms = 1000;
        atomic_store(&s_connected, true);
        esp_wifi_set_ps(WIFI_PS_NONE);
        xEventGroupSetBits(s_wifi_events, WIFI_CONNECTED_BIT);
    }
}

esp_err_t board_wifi_connect(const char *ssid, const char *password, int timeout_ms) {
    if (!s_wifi_events) s_wifi_events = xEventGroupCreate();
    xEventGroupClearBits(s_wifi_events, WIFI_CONNECTED_BIT);

    static bool inited = false;
    if (!inited) {
        ESP_ERROR_CHECK(esp_netif_init());
        ESP_ERROR_CHECK(esp_event_loop_create_default());
        esp_netif_create_default_wifi_sta();

        wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
        ESP_ERROR_CHECK(esp_wifi_init(&cfg));
        ESP_ERROR_CHECK(esp_event_handler_instance_register(
            WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL, NULL));
        ESP_ERROR_CHECK(esp_event_handler_instance_register(
            IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, NULL, NULL));
        inited = true;
    }

    wifi_config_t wifi_config = { 0 };
    strlcpy((char *)wifi_config.sta.ssid, ssid, sizeof(wifi_config.sta.ssid));
    strlcpy((char *)wifi_config.sta.password, password, sizeof(wifi_config.sta.password));
    wifi_config.sta.threshold.authmode = (password && password[0])
                                             ? WIFI_AUTH_WPA2_PSK
                                             : WIFI_AUTH_OPEN;

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi_config));
    ESP_ERROR_CHECK(esp_wifi_start());

    EventBits_t bits = xEventGroupWaitBits(
        s_wifi_events, WIFI_CONNECTED_BIT,
        pdFALSE, pdFALSE, pdMS_TO_TICKS(timeout_ms));

    return (bits & WIFI_CONNECTED_BIT) ? ESP_OK : ESP_ERR_TIMEOUT;
}

bool board_wifi_connected(void) {
    return atomic_load(&s_connected);
}

void board_wifi_ip(char *buf, size_t len) {
    if (!buf || len == 0) return;
    taskENTER_CRITICAL(&s_ip_mux);
    strlcpy(buf, s_ip_str, len);
    taskEXIT_CRITICAL(&s_ip_mux);
}

int board_wifi_rssi(void) {
    if (!atomic_load(&s_connected)) return 0;
    wifi_ap_record_t info = { 0 };
    if (esp_wifi_sta_get_ap_info(&info) == ESP_OK) {
        return info.rssi;
    }
    return 0;
}

void board_sntp_start(void) {
    static bool started = false;
    if (started) return;
    esp_sntp_config_t config = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
    config.start = true;
    esp_netif_sntp_init(&config);
    started = true;
    ESP_LOGI(TAG, "SNTP started");
}
