// host_ota.cpp — Programmable mock implementation of ota_platform_* hooks.
#include "host_ota.h"

#include <mutex>

namespace {

std::mutex s_mtx;
MockOtaFlashHandler s_flashHandler;
OtaPartitionInfo s_partInfo{"ota_0", "valid", false};
int s_confirmCount = 0;
std::vector<std::string> s_flashCalls;
std::string s_lastExpectedSha;

}  // namespace

void host_ota_reset() {
    std::lock_guard<std::mutex> lk(s_mtx);
    s_flashHandler = nullptr;
    s_partInfo = {"ota_0", "valid", false};
    s_confirmCount = 0;
    s_flashCalls.clear();
    s_lastExpectedSha.clear();
}

void host_ota_set_flash_handler(MockOtaFlashHandler handler) {
    std::lock_guard<std::mutex> lk(s_mtx);
    s_flashHandler = std::move(handler);
}

void host_ota_set_partition_info(const OtaPartitionInfo &info) {
    std::lock_guard<std::mutex> lk(s_mtx);
    s_partInfo = info;
}

int host_ota_confirm_count() {
    std::lock_guard<std::mutex> lk(s_mtx);
    return s_confirmCount;
}

std::vector<std::string> host_ota_flash_calls() {
    std::lock_guard<std::mutex> lk(s_mtx);
    return s_flashCalls;
}

std::string host_ota_last_expected_sha256() {
    std::lock_guard<std::mutex> lk(s_mtx);
    return s_lastExpectedSha;
}

bool ota_platform_flash(const std::string &firmwareUrl, const OtaProgressCb &onProgress,
                        std::string &outError, const std::string &expectedSha256) {
    MockOtaFlashHandler h;
    {
        std::lock_guard<std::mutex> lk(s_mtx);
        s_flashCalls.push_back(firmwareUrl);
        s_lastExpectedSha = expectedSha256;
        h = s_flashHandler;
    }
    if (!h) {
        outError = "No mock OTA handler configured";
        return false;
    }
    return h(firmwareUrl, onProgress, outError);
}

void ota_platform_confirm_app() {
    std::lock_guard<std::mutex> lk(s_mtx);
    s_confirmCount++;
    if (s_partInfo.pendingVerify) {
        s_partInfo.pendingVerify = false;
        s_partInfo.stateLabel = "valid";
    }
}

OtaPartitionInfo ota_platform_partition_info() {
    std::lock_guard<std::mutex> lk(s_mtx);
    return s_partInfo;
}
