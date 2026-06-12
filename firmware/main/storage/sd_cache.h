// Persistent cover + manifest cache backed by the on-board microSD.
//
// All paths live under /sdcard/yoto/:
//   covers240/<cardId>.565   raw 240x240 RGB565 (115,200 bytes)
//   details/<cardId>.json    rich card-detail JSON sidecars
//   manifest.bin             versioned binary library metadata (v8)
//
// POSIX stdio over ESP-IDF VFS-FAT (SDMMC host). Reads are synchronous;
// writes are atomic via .tmp + rename.
#pragma once

#include <string>
#include <vector>
#include <cstdint>

struct CardMeta {
    std::string id;
    std::string title;
    std::string author;
    std::string coverUrl;     // Yoto CDN cover URL
    std::string shareType;
    std::string playbackType;
    std::string series;
    int sequenceNumber = -1;
    int duration = 0;
    std::string addedAt;
    std::string lastPlayedAt;
};

namespace sdcache {

bool begin();   // ensure /sdcard/yoto dirs exist; safe to call repeatedly
bool ready();

// Covers (RGB565, fixed-size THUMB_BYTES).
bool loadCover(const std::string &id, uint8_t *buf, size_t buf_bytes);
bool saveCover(const std::string &id, const uint8_t *buf, size_t buf_bytes);
bool hasCover(const std::string &id);

// Rich card detail JSON sidecars from /card/family/library.
bool loadDetailJson(const std::string &id, std::string &outJson);
bool saveDetailJson(const std::string &id, const char *json, size_t len);
bool loadDetailsSignature(std::string &outSignature);
bool saveDetailsSignature(const std::string &signature);

// Manifest (full card list + content signature). Format v8 only.
bool saveManifest(const std::string &signature, const std::vector<CardMeta> &cards);
bool loadManifest(std::string &outSignature, std::vector<CardMeta> &outCards);

struct Stats {
    uint32_t coverCount = 0;
    uint64_t coverBytes = 0;
    bool manifestPresent = false;
};
bool stats(Stats &out);
bool purge();   // deletes the /sdcard/yoto cache tree and recreates it

}  // namespace sdcache
