// host_http.cpp — Programmable mock implementation of http_util.h.
#include "host_http.h"

#include <cstring>
#include <mutex>

namespace {

std::mutex s_mtx;
MockHttpHandler s_handler;
MockDownloadHandler s_dlHandler;
std::vector<HttpCall> s_calls;
int s_keepAliveCloses = 0;

}  // namespace

void host_http_reset() {
    std::lock_guard<std::mutex> lk(s_mtx);
    s_handler = nullptr;
    s_dlHandler = nullptr;
    s_calls.clear();
    s_keepAliveCloses = 0;
}

void host_http_set_handler(MockHttpHandler handler) {
    std::lock_guard<std::mutex> lk(s_mtx);
    s_handler = std::move(handler);
}

void host_http_set_download_handler(MockDownloadHandler handler) {
    std::lock_guard<std::mutex> lk(s_mtx);
    s_dlHandler = std::move(handler);
}

std::vector<HttpCall> host_http_calls() {
    std::lock_guard<std::mutex> lk(s_mtx);
    return s_calls;
}

void host_http_clear_calls() {
    std::lock_guard<std::mutex> lk(s_mtx);
    s_calls.clear();
}

int host_http_keepalive_closes() {
    std::lock_guard<std::mutex> lk(s_mtx);
    return s_keepAliveCloses;
}

HttpResponse httpGet(const std::string &url, const HttpHeaders &headers, int, size_t maxBody) {
    HttpCall call{"GET", url, "", headers};
    MockHttpHandler h;
    {
        std::lock_guard<std::mutex> lk(s_mtx);
        s_calls.push_back(call);
        h = s_handler;
    }
    if (!h) return HttpResponse{};
    HttpResponse res = h(call);
    if (maxBody && res.body.size() > maxBody) {
        res.status = -1;
        res.body.clear();
    }
    return res;
}

HttpResponse httpPost(const std::string &url, const std::string &body,
                      const char *, const HttpHeaders &headers, int) {
    HttpCall call{"POST", url, body, headers};
    MockHttpHandler h;
    {
        std::lock_guard<std::mutex> lk(s_mtx);
        s_calls.push_back(call);
        h = s_handler;
    }
    if (!h) return HttpResponse{};
    return h(call);
}

int httpDownload(const std::string &url, uint8_t *buf, size_t bufSize,
                 const HttpHeaders &headers, int) {
    MockDownloadHandler h;
    {
        std::lock_guard<std::mutex> lk(s_mtx);
        s_calls.push_back({"DOWNLOAD", url, "", headers});
        h = s_dlHandler;
    }
    if (!h || !buf) return -1;
    MockBinResponse res = h(url, headers);
    if (res.status != 200 || res.data.size() > bufSize) return -1;
    memcpy(buf, res.data.data(), res.data.size());
    return (int)res.data.size();
}

void httpCloseKeepAlive() {
    std::lock_guard<std::mutex> lk(s_mtx);
    s_keepAliveCloses++;
}
