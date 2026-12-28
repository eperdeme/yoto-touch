#pragma once
// Programmable mock OTA platform backend for host tests and the headless emulator.

#include <functional>
#include <string>
#include <vector>

#include "net/ota_update.h"

using MockOtaFlashHandler = std::function<bool(const std::string &firmwareUrl,
                                               const OtaProgressCb &onProgress,
                                               std::string &outError)>;

void host_ota_reset();
void host_ota_set_flash_handler(MockOtaFlashHandler handler);
void host_ota_set_partition_info(const OtaPartitionInfo &info);

int host_ota_confirm_count();
std::vector<std::string> host_ota_flash_calls();
std::string host_ota_last_expected_sha256();
