// Persistent cover + manifest cache backed by the on-board microSD.
//
// All paths live under /sdcard/yoto/:
//   covers160/<cardId>.565   raw 160x160 RGB565 (51,200 bytes)
//   covers320/<cardId>.565   raw 320x320 RGB565 (204,800 bytes)
//   details/<cardId>.json    rich card-detail JSON sidecars
//   manifest.bin             versioned binary library metadata (v9 + CRC32)
//
// POSIX stdio over ESP-IDF VFS-FAT (SDMMC host). Reads are synchronous;
// writes are atomic via .tmp + fsync + rename.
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

// Grid covers (RGB565, THUMB_BYTES = 160x160x2).
bool loadCover(const std::string &id, uint8_t *buf, size_t buf_bytes);
bool saveCover(const std::string &id, const uint8_t *buf, size_t buf_bytes);
bool hasCover(const std::string &id);
bool removeCover(const std::string &id);

// Detail covers (RGB565, DETAIL_COVER_BYTES = 320x320x2).
bool loadDetailCover(const std::string &id, uint8_t *buf, size_t buf_bytes);
bool saveDetailCover(const std::string &id, const uint8_t *buf, size_t buf_bytes);
bool hasDetailCover(const std::string &id);
bool removeDetailCover(const std::string &id);

// Rich card detail JSON sidecars from /card/family/library.
bool hasDetailJson(const std::string &id);
bool loadDetailJson(const std::string &id, std::string &outJson);
bool saveDetailJson(const std::string &id, const char *json, size_t len);
bool removeDetailJson(const std::string &id);
bool loadDetailsSignature(std::string &outSignature);
bool saveDetailsSignature(const std::string &signature);

// Manifest (full card list + content signature). Format v9 + IEEE CRC32 only.
bool saveManifest(const std::string &signature, const std::vector<CardMeta> &cards);
bool loadManifest(std::string &outSignature, std::vector<CardMeta> &outCards);

// Remove orphaned cover/detail files whose card IDs are no longer in `validIds`.
size_t pruneOrphans(const std::vector<std::string> &validIds);

struct Stats {
    uint32_t coverCount = 0;
    uint32_t detailCoverCount = 0;
    uint64_t coverBytes = 0;
    uint64_t totalMB = 0;
    uint64_t freeMB = 0;
    bool manifestPresent = false;
};
bool stats(Stats &out);
bool purge();   // deletes the /sdcard/yoto cache tree and recreates it

}  // namespace sdcache
