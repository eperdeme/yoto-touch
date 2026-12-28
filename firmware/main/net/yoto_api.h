#pragma once
// yoto_api.h — Direct Yoto cloud API client, ESP-IDF port.
// Handles OAuth device-code auth, library fetch, cover download, player control.
// All functions are blocking (intended to run on the net task, not the UI task).

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>
#include "app/psram.h"

// ---------- Auth ----------
// Returns true if we have a refresh token in NVS.
bool yotoAuthReady();
// Returns true if refresh failed due to explicit OAuth revocation (invalid_grant).
bool yotoAuthRevoked();

struct DeviceCodeResult {
    std::string userCode;
    std::string verificationUri;
    std::string verificationUriComplete;
    std::string deviceCode;
    int interval = 5;     // poll interval in seconds
    int expiresIn = 300;  // seconds until code expires
    bool ok = false;
};
DeviceCodeResult yotoStartDeviceFlow();

// Poll for token completion. Returns "authorized", "pending", "slow_down", "expired" or "error".
std::string yotoPollDeviceFlow(const std::string &deviceCode);

// Refresh access token if expired. Returns true on success.
bool yotoEnsureToken();

std::string yotoGetAccessToken();

// Forget stored tokens (sign out).
void yotoClearTokens();

// ---------- Devices ----------
struct YotoDevice {
    std::string deviceId;
    std::string name;
    bool online = false;
};
bool yotoListDevices(std::vector<YotoDevice> &out);

// Get or cache the selected device ID / name.
std::string yotoGetDeviceId();
std::string yotoGetDeviceName();
void yotoSetDevice(const std::string &deviceId, const std::string &name);
// Update selected device in memory only (no NVS write; safe from Core 1 UI).
void yotoSelectDeviceInMemory(const std::string &deviceId, const std::string &name);

struct YotoDeviceState {
    int currentVolume = -1;
    int maxVolumeLimit = 100;
    bool maxKnown = false;
    int batteryLevel = -1;
    int dayMode = -1;
    bool online = true;
    std::string activeCardId;
    std::string activeChapterKey;
    std::string playbackStatus;
};
bool yotoFetchDeviceState(YotoDeviceState &out);

// ---------- Library ----------
struct YotoCard {
    std::string cardId;
    std::string title;
    std::string author;
    std::string coverUrl;     // Yoto CDN cover URL
    std::string shareType;
    std::string playbackType;
    std::string series;
    int sequenceNumber = -1;  // -1 if unset
    int duration = 0;         // seconds, 0 if unset
    std::string addedAt;
    std::string lastPlayedAt;
};
using YotoCardList = PsramVector<YotoCard>;
bool yotoFetchLibrary(YotoCardList &out);

// ---------- Card detail ----------
struct YotoChapter {
    std::string key;
    std::string title;
    int duration = 0;
};

struct YotoCardDetail {
    std::string description;
    int chapterCount = 0;
    int trackCount = 0;
    std::string narrator;
    std::string genre;
    std::string author;
    std::string series;
    std::string language;
    int sequenceNumber = -1;
    int duration = 0;
    std::vector<YotoChapter> chapters;
};
bool yotoFetchCardDetail(const std::string &cardId, YotoCardDetail &out);
// Parse chapters from cached SD sidecar JSON only (no network I/O).
bool yotoParseCachedCardChapters(const std::string &cardId, std::vector<YotoChapter> &out);
bool yotoFetchRawContentJson(const std::string &cardId, std::string &outJson);
// Raw GET /card/family/library body (diagnostics export; call from netTask only).
bool yotoFetchRawLibraryJson(std::string &outJson);

// ---------- Player control ----------
bool yotoPlayCard(const std::string &cardId, const std::string &chapterKey = "");
bool yotoPause();
bool yotoResume();
bool yotoStop();
bool yotoSetVolume(int vol);

// ---------- Cover download ----------
// Download PNG or JPEG cover and decode to a newly allocated 64-byte aligned PSRAM
// RGB565 buffer of thumbSize x thumbSize (letterboxed). Caller owns *outRgb565
// and must free it with heap_caps_free().
bool yotoDownloadCover(const std::string &url, uint8_t **outRgb565, int thumbSize);

// ---------- Diagnostics ----------
struct YotoApiMemoryStats {
    size_t coverScratchBytes = 0;
    size_t lastLibraryBodyBytes = 0;
    size_t lastDetailJsonBytes = 0;
};
YotoApiMemoryStats yotoApiMemoryStats();

// ---------- Init ----------
void yotoApiInit();
