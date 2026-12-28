#pragma once
// ota_update.h — Portable HTTPS OTA manifest parsing, version comparison,
// and platform-backed streaming firmware update interface.

#include <cstdint>
#include <functional>
#include <string>

#include "app/config.h"

enum class OtaState : uint8_t {
    Idle = 0,
    Checking,
    UpToDate,
    Available,
    Downloading,
    Verifying,
    Rebooting,
    Error,
};

struct OtaCheckResult {
    bool ok = false;
    bool updateAvailable = false;
    std::string currentVersion;
    std::string latestVersion;
    std::string firmwareUrl;
    std::string expectedSha256;
    std::string error;
};

struct OtaPartitionInfo {
    std::string runningLabel;
    std::string stateLabel;
    bool pendingVerify = false;
};

using OtaProgressCb = std::function<void(int percent, uint32_t downloadedBytes, uint32_t totalBytes)>;

// Compare two semver-like version strings (optional leading 'v'/'V', optional
// prerelease '-...' and build '+...'). Returns <0 if a<b, 0 if equal, >0 if a>b.
int otaCompareVersions(const std::string &a, const std::string &b);

// Resolve relPath against baseUrl (supports absolute http(s)://, root-relative /...,
// and relative paths).
std::string otaResolveUrl(const std::string &baseUrl, const std::string &relPath);

// Parse an ESP Web Tools manifest.json for the ESP32-P4 app binary (offset 0x20000).
// When allowPrerelease is true (Unstable channel), any version string different
// from currentVersion is offered as an update.
bool otaParseManifest(const std::string &json, const std::string &manifestUrl,
                      const std::string &currentVersion, OtaCheckResult &out,
                      bool allowPrerelease = false);

// Fetch and parse manifestUrl (call from netTask only).
OtaCheckResult otaCheckForUpdate(const std::string &manifestUrl = YOTO_OTA_MANIFEST_URL,
                                 bool allowPrerelease = false);

// Stream-flash an HTTPS firmware binary using the platform backend (call from netTask only).
bool otaPerformUpdate(const std::string &firmwareUrl, const OtaProgressCb &onProgress,
                      std::string &outError, const std::string &expectedSha256 = "");

// Confirm running OTA app is healthy (cancels bootloader rollback if pending verify).
void otaConfirmRunningApp();

// Return metadata about the currently running OTA partition.
OtaPartitionInfo otaGetPartitionInfo();

// Platform backend hooks (ota_platform_esp.cpp on ESP32-P4, host_ota.cpp on host).
bool ota_platform_flash(const std::string &firmwareUrl, const OtaProgressCb &onProgress,
                        std::string &outError, const std::string &expectedSha256 = "");
void ota_platform_confirm_app();
OtaPartitionInfo ota_platform_partition_info();
