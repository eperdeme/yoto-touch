#pragma once
// Mock HTTP transport implementing firmware/main/net/http_util.h for host tests
// and the headless emulator.

#include <cstdint>
#include <functional>
#include <string>
#include <vector>
#include "net/http_util.h"

struct HttpCall {
    std::string method;
    std::string url;
    std::string body;
    HttpHeaders headers;
};

struct MockBinResponse {
    int status = -1;
    std::vector<uint8_t> data;
};

using MockHttpHandler = std::function<HttpResponse(const HttpCall &)>;
using MockDownloadHandler = std::function<MockBinResponse(const std::string &url, const HttpHeaders &headers)>;

void host_http_reset();
void host_http_set_handler(MockHttpHandler handler);
void host_http_set_download_handler(MockDownloadHandler handler);

std::vector<HttpCall> host_http_calls();
void host_http_clear_calls();
int  host_http_keepalive_closes();
