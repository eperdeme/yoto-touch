#pragma once
// Thin blocking HTTP(S) helper over esp_http_client with the IDF certificate
// bundle. Collects response bodies directly into PSRAM. Call only from netTask.

#include <cstdint>
#include <string>
#include <utility>
#include <vector>
#include "app/psram.h"

struct HttpResponse {
    int status = -1;          // <0 = transport error (timeout/TLS/conn reset)
    PsramString body;
};

using HttpHeaders = std::vector<std::pair<std::string, std::string>>;

// GET `url`, optionally with headers. Body capped at maxBody (default 4MB).
HttpResponse httpGet(const std::string &url, const HttpHeaders &headers = {},
                     int timeoutMs = 15000, size_t maxBody = 4 * 1024 * 1024);

// POST with a body. contentType applied unless overridden in headers.
HttpResponse httpPost(const std::string &url, const std::string &body,
                      const char *contentType, const HttpHeaders &headers = {},
                      int timeoutMs = 15000);

// Download a binary resource into a caller-provided buffer (follows redirects,
// reuses keep-alive TLS connection when possible). Returns bytes written, or -1
// on failure / overflow.
int httpDownload(const std::string &url, uint8_t *buf, size_t bufSize,
                 const HttpHeaders &headers = {}, int timeoutMs = 20000);

// Close any persistent keep-alive HTTP client handle.
void httpCloseKeepAlive();
