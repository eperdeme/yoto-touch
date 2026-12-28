#pragma once
// Core-0 network worker task + thread-safe UI request queue and result mailboxes.
// The net task NEVER touches LVGL objects; UI polls mailboxes from its timer.

#include <cstdint>
#include <string>
#include <vector>
#include "net/ota_update.h"
#include "net/yoto_api.h"
#include "storage/sd_cache.h"

void net_task_start();
bool net_task_is_alive();
uint32_t net_task_stack_hwm();

// Non-blocking enqueue helpers (called from LVGL UI thread on Core 1)
void net_play_card(const std::string &cardId, const std::string &chapterKey = "");
void net_pause();
void net_resume();
void net_stop();
void net_set_volume(int vol);
void net_set_device(const std::string &deviceId, const std::string &name);
void net_fetch_devices();
void net_fetch_device_state();
void net_fetch_manifest();
void net_fetch_page(int page);
void net_fetch_covers(const std::vector<std::string> &cardIds);
void net_fetch_detail(const std::string &cardId);
void net_fetch_detail_cover(const std::string &cardId);
void net_fill_cover(int libraryIndex);
void net_sign_out();
void net_ota_check(const std::string &manifestUrl = "", bool allowPrerelease = false);
void net_ota_install(const std::string &firmwareUrl, const std::string &targetVersion,
                     const std::string &expectedSha256 = "");
bool net_ota_in_progress();

// Blocking helper (safe from console/non-UI tasks): asks Core-0 netTask to fetch
// GET /content/{cardId} and returns the raw JSON response.
bool net_fetch_raw_content(const std::string &cardId, std::string &outJson,
                           uint32_t timeoutMs = 12000);
// Blocking helper: raw GET /card/family/library JSON (full library export).
bool net_fetch_raw_library(std::string &outJson, uint32_t timeoutMs = 45000);

// Non-blocking mailbox pollers (called from LVGL UI thread on Core 1)
bool net_needs_setup();
bool net_pop_status(std::string &outStatus);
bool net_get_auth_prompt(bool &outActive, std::string &outUserCode, std::string &outUri);
bool net_pop_manifest(bool &outOk, std::vector<CardMeta> &outCards);
bool net_pop_invalidated_covers(std::vector<std::string> &outIds);
bool net_pop_page_ready(int &outPage);
bool net_pop_covers_ready(bool &outDone);
bool net_pop_detail(std::string &outCardId, YotoCardDetail &outDetail);
bool net_pop_detail_cover(std::string &outCardId, uint8_t *&outRgb565, bool &outOk);
bool net_pop_devices(bool &outOk, std::vector<YotoDevice> &outDevices);
bool net_pop_device_state(bool &outOk, YotoDeviceState &outState);
struct NetToast {
    bool isError = false;
    bool refreshDeviceState = false;
    std::string message;
};

bool net_pop_cache_fill(int &outIndex, bool &outSaved);
bool net_pop_toast(NetToast &outToast);

struct NetOtaStatus {
    OtaState state = OtaState::Idle;
    int percent = 0;
    uint32_t downloadedBytes = 0;
    uint32_t totalBytes = 0;
    std::string currentVersion;
    std::string latestVersion;
    std::string firmwareUrl;
    std::string expectedSha256;
    std::string message;
};

bool net_pop_ota_status(NetOtaStatus &outStatus);
NetOtaStatus net_get_ota_status();
