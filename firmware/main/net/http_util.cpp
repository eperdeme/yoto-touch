// http_util.cpp — esp_http_client wrapper with PSRAM body sink, cert bundle,
// and keep-alive connection reuse for cover downloads and api.yotoplay.com.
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

bool isApiKeepAliveUrl(const std::string &url) {
    static const char kApiPrefix[] = "https://api.yotoplay.com/";
    return url.rfind(kApiPrefix, 0) == 0;
}

std::string extractOrigin(const std::string &url) {
    size_t schemeEnd = url.find("://");
    if (schemeEnd == std::string::npos) return "";
    size_t pathStart = url.find('/', schemeEnd + 3);
    return (pathStart == std::string::npos) ? url : url.substr(0, pathStart);
}

esp_http_client_handle_t s_dlClient = nullptr;
esp_http_client_handle_t s_apiClient = nullptr;
std::string s_apiOrigin;

void closeApiClient() {
    if (s_apiClient) {
        esp_http_client_set_user_data(s_apiClient, nullptr);
        esp_http_client_cleanup(s_apiClient);
        s_apiClient = nullptr;
    }
    s_apiOrigin.clear();
}

}  // namespace

HttpResponse httpGet(const std::string &url, const HttpHeaders &headers,
                     int timeoutMs, size_t maxBody) {
    HttpResponse res;
    BodySink sink;
    sink.out = &res.body;
    sink.maxBody = maxBody;

    const bool useKeepAlive = isApiKeepAliveUrl(url);
    const std::string origin = useKeepAlive ? extractOrigin(url) : "";

    for (int attempt = 0; attempt < 2; attempt++) {
        res.body.clear();
        res.status = -1;
        sink.overflow = false;

        esp_http_client_handle_t client = nullptr;
        if (useKeepAlive) {
            if (s_apiClient && s_apiOrigin != origin) {
                closeApiClient();
            }
            if (!s_apiClient) {
                s_apiClient = makeClient(url, timeoutMs, &sink, true);
                s_apiOrigin = origin;
            } else {
                esp_http_client_set_url(s_apiClient, url.c_str());
                esp_http_client_set_timeout_ms(s_apiClient, timeoutMs);
                esp_http_client_set_method(s_apiClient, HTTP_METHOD_GET);
                esp_http_client_set_post_field(s_apiClient, nullptr, 0);
                esp_http_client_delete_header(s_apiClient, "Content-Type");
                esp_http_client_delete_header(s_apiClient, "Authorization");
                esp_http_client_set_user_data(s_apiClient, &sink);
            }
            client = s_apiClient;
        } else {
            client = makeClient(url, timeoutMs, &sink, false);
        }
        if (!client) return res;
        applyHeaders(client, headers);

        esp_err_t err = esp_http_client_perform(client);
        if (err == ESP_OK) {
            res.status = esp_http_client_get_status_code(client);
            if (useKeepAlive) {
                esp_http_client_set_user_data(s_apiClient, nullptr);
            } else {
                esp_http_client_cleanup(client);
            }
            return res;
        }

        ESP_LOGW(TAG, "GET %s failed: %s%s", url.c_str(), esp_err_to_name(err),
                 sink.overflow ? " (body too large)" : "");
        if (useKeepAlive) {
            closeApiClient();
        } else {
            esp_http_client_cleanup(client);
        }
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

    const bool useKeepAlive = isApiKeepAliveUrl(url);
    const std::string origin = useKeepAlive ? extractOrigin(url) : "";
    const int maxAttempts = useKeepAlive ? 2 : 1;

    for (int attempt = 0; attempt < maxAttempts; attempt++) {
        res.body.clear();
        res.status = -1;
        sink.overflow = false;

        bool reused = false;
        esp_http_client_handle_t client = nullptr;
        if (useKeepAlive) {
            if (s_apiClient && s_apiOrigin != origin) {
                closeApiClient();
            }
            if (!s_apiClient) {
                s_apiClient = makeClient(url, timeoutMs, &sink, true);
                s_apiOrigin = origin;
            } else {
                reused = true;
                esp_http_client_set_url(s_apiClient, url.c_str());
                esp_http_client_set_timeout_ms(s_apiClient, timeoutMs);
                esp_http_client_delete_header(s_apiClient, "Content-Type");
                esp_http_client_delete_header(s_apiClient, "Authorization");
                esp_http_client_set_user_data(s_apiClient, &sink);
            }
            client = s_apiClient;
        } else {
            client = makeClient(url, timeoutMs, &sink, false);
        }
        if (!client) return res;

        esp_http_client_set_method(client, HTTP_METHOD_POST);
        if (contentType) esp_http_client_set_header(client, "Content-Type", contentType);
        applyHeaders(client, headers);
        esp_http_client_set_post_field(client, body.c_str(), body.size());

        esp_err_t err = esp_http_client_perform(client);
        if (err == ESP_OK) {
            res.status = esp_http_client_get_status_code(client);
            if (useKeepAlive) {
                esp_http_client_set_user_data(s_apiClient, nullptr);
            } else {
                esp_http_client_cleanup(client);
            }
            return res;
        }

        if (useKeepAlive) {
            closeApiClient();
        } else {
            esp_http_client_cleanup(client);
        }
        res.status = -1;
        res.body.clear();

        // Only retry POST if a previously open keep-alive socket failed (stale connection).
        if (!reused || attempt == maxAttempts - 1) {
            ESP_LOGW(TAG, "POST %s failed: %s", url.c_str(), esp_err_to_name(err));
            break;
        }
    }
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
            // Clear pointer to stack-local `sink` before returning so later
            // disconnect events inside esp_http_client_cleanup() never dangle.
            esp_http_client_set_user_data(s_dlClient, nullptr);
            return (int)sink.written;
        }

        // Transport failure or stale keep-alive connection: reset client and retry once.
        esp_http_client_set_user_data(s_dlClient, nullptr);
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
        esp_http_client_set_user_data(s_dlClient, nullptr);
        esp_http_client_cleanup(s_dlClient);
        s_dlClient = nullptr;
    }
    closeApiClient();
}
