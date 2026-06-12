#pragma once
// yoto_api.h — Direct Yoto cloud API client, ESP-IDF port.
// Handles OAuth device-code auth, library fetch, cover download, player control.
// All functions are blocking (intended to run on the net task, not the UI task).

#include <string>
#include <vector>
#include "app/psram.h"

// ---------- Auth ----------
// Returns true if we have a refresh token in NVS.
bool yotoAuthReady();

// Start device code flow. Returns user_code and verification_uri for display.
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

// Poll for token completion. Returns "authorized", "pending", "expired" or "error".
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

// Get or cache the first device ID.
std::string yotoGetDeviceId();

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
};
bool yotoFetchCardDetail(const std::string &cardId, YotoCardDetail &out);

// ---------- Player control ----------
bool yotoPlayCard(const std::string &cardId);
bool yotoPause();
bool yotoResume();
bool yotoStop();
bool yotoSetVolume(int vol);

// ---------- Cover download ----------
// Download PNG cover and decode to a newly allocated RGB565 buffer of
// thumbSize x thumbSize (letterboxed). Caller owns *outRgb565 and must free
// it with heap_caps_free().
bool yotoDownloadCover(const std::string &url, uint8_t **outRgb565, int thumbSize);

// ---------- Init ----------
void yotoApiInit();
