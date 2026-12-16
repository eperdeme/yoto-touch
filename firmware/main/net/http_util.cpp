// http_util.cpp — esp_http_client wrapper with PSRAM body sink, cert bundle,
// and keep-alive connection reuse for cover downloads.
#include "http_util.h"

#include <cstdlib>
#include <cstring>
#include <strings.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "esp_log.h"

static const char *TAG = "http";

namespace {

struct BodySink {
    PsramString *out = nullptr;     // PSRAM string sink (httpGet/httpPost)
    uint8_t *buf = nullptr;         // raw sink (httpDownload)
    size_t bufSize = 0;
    size_t written = 0;
    size_t maxBody = 0;
    bool overflow = false;
};

esp_err_t eventHandler(esp_http_client_event_t *evt) {
    BodySink *sink = static_cast<BodySink *>(evt->user_data);
    if (!sink) return ESP_OK;

    if (evt->event_id == HTTP_EVENT_ON_HEADER) {
        if (sink->out && evt->header_key && evt->header_value &&
            strcasecmp(evt->header_key, "Content-Length") == 0) {
            long cl = atol(evt->header_value);
            if (cl > 0 && (!sink->maxBody || (size_t)cl <= sink->maxBody)) {
                sink->out->reserve((size_t)cl);
            }
        }
    } else if (evt->event_id == HTTP_EVENT_ON_DATA) {
        if (sink->out) {
            if (sink->maxBody && sink->out->size() + (size_t)evt->data_len > sink->maxBody) {
                sink->overflow = true;
                return ESP_FAIL;
            }
            sink->out->append(static_cast<const char *>(evt->data), evt->data_len);
        } else if (sink->buf) {
            if (sink->written + (size_t)evt->data_len > sink->bufSize) {
                sink->overflow = true;
                return ESP_FAIL;
            }
            memcpy(sink->buf + sink->written, evt->data, evt->data_len);
            sink->written += evt->data_len;
        }
    }
    return ESP_OK;
}

esp_http_client_handle_t makeClient(const std::string &url, int timeoutMs,
                                    BodySink *sink, bool keepAlive = false) {
    esp_http_client_config_t cfg = {};
    cfg.url = url.c_str();
    cfg.timeout_ms = timeoutMs;
    cfg.crt_bundle_attach = esp_crt_bundle_attach;
    cfg.event_handler = eventHandler;
    cfg.user_data = sink;
    cfg.buffer_size = 4096;
    cfg.buffer_size_tx = 2048;
    cfg.disable_auto_redirect = false;
    cfg.max_redirection_count = 5;
    cfg.keep_alive_enable = keepAlive;
    return esp_http_client_init(&cfg);
}

void applyHeaders(esp_http_client_handle_t client, const HttpHeaders &headers) {
    for (const auto &h : headers) {
        esp_http_client_set_header(client, h.first.c_str(), h.second.c_str());
    }
}

esp_http_client_handle_t s_dlClient = nullptr;

}  // namespace

HttpResponse httpGet(const std::string &url, const HttpHeaders &headers,
                     int timeoutMs, size_t maxBody) {
    HttpResponse res;
    BodySink sink;
    sink.out = &res.body;
    sink.maxBody = maxBody;

    for (int attempt = 0; attempt < 2; attempt++) {
        res.body.clear();
        res.status = -1;
        sink.overflow = false;

        esp_http_client_handle_t client = makeClient(url, timeoutMs, &sink);
        if (!client) return res;
        applyHeaders(client, headers);

        esp_err_t err = esp_http_client_perform(client);
        if (err == ESP_OK) {
            res.status = esp_http_client_get_status_code(client);
            esp_http_client_cleanup(client);
            return res;
        }
        ESP_LOGW(TAG, "GET %s failed: %s%s", url.c_str(), esp_err_to_name(err),
                 sink.overflow ? " (body too large)" : "");
        esp_http_client_cleanup(client);
        res.body.clear();
        if (sink.overflow || attempt == 1) break;
        vTaskDelay(pdMS_TO_TICKS(250));
    }
    return res;
}

HttpResponse httpPost(const std::string &url, const std::string &body,
                      const char *contentType, const HttpHeaders &headers,
                      int timeoutMs) {
    HttpResponse res;
    BodySink sink;
    sink.out = &res.body;
    sink.maxBody = 256 * 1024;

    esp_http_client_handle_t client = makeClient(url, timeoutMs, &sink);
    if (!client) return res;
    esp_http_client_set_method(client, HTTP_METHOD_POST);
    if (contentType) esp_http_client_set_header(client, "Content-Type", contentType);
    applyHeaders(client, headers);
    esp_http_client_set_post_field(client, body.c_str(), body.size());

    esp_err_t err = esp_http_client_perform(client);
    if (err == ESP_OK) {
        res.status = esp_http_client_get_status_code(client);
    } else {
        ESP_LOGW(TAG, "POST %s failed: %s", url.c_str(), esp_err_to_name(err));
        res.status = -1;
        res.body.clear();
    }
    esp_http_client_cleanup(client);
    return res;
}

int httpDownload(const std::string &url, uint8_t *buf, size_t bufSize,
                 const HttpHeaders &headers, int timeoutMs) {
    BodySink sink;
    sink.buf = buf;
    sink.bufSize = bufSize;

    for (int attempt = 0; attempt < 2; attempt++) {
        sink.written = 0;
        sink.overflow = false;

        if (!s_dlClient) {
            s_dlClient = makeClient(url, timeoutMs, &sink, true);
            if (!s_dlClient) return -1;
        } else {
            esp_http_client_set_url(s_dlClient, url.c_str());
            esp_http_client_set_timeout_ms(s_dlClient, timeoutMs);
            esp_http_client_set_user_data(s_dlClient, &sink);
        }
        applyHeaders(s_dlClient, headers);

        esp_err_t err = esp_http_client_perform(s_dlClient);
        int status = (err == ESP_OK) ? esp_http_client_get_status_code(s_dlClient) : -1;

        if (err == ESP_OK && status == 200) {
            return (int)sink.written;
        }

        // Transport failure or stale keep-alive connection: reset client and retry once.
        esp_http_client_cleanup(s_dlClient);
        s_dlClient = nullptr;

        if (err == ESP_OK && status != 200) {
            ESP_LOGW(TAG, "download %s -> HTTP %d", url.c_str(), status);
            return -1;
        }
        if (sink.overflow) {
            ESP_LOGW(TAG, "download %s -> buffer overflow", url.c_str());
            return -1;
        }
        if (attempt == 1) {
            ESP_LOGW(TAG, "download %s failed: %s", url.c_str(), esp_err_to_name(err));
        }
    }
    return -1;
}

void httpCloseKeepAlive() {
    if (s_dlClient) {
        esp_http_client_cleanup(s_dlClient);
        s_dlClient = nullptr;
    }
}
