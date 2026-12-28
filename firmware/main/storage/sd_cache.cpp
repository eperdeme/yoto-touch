// sd_cache.cpp — SD-backed cover/manifest cache over ESP-IDF VFS-FAT.
// The SDMMC driver DMAs from internal RAM; we stage through a small internal
// bounce buffer so callers can pass PSRAM pointers safely.
#include "sd_cache.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include <unordered_set>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#ifdef ESP_PLATFORM
#include "esp_attr.h"
#else
#define DMA_ATTR
#endif
#include "app/config.h"
#include "board/board.h"

static const char *TAG = "sd_cache";

namespace sdcache {

static SemaphoreHandle_t s_sdMtx = nullptr;

struct SdLock {
    SdLock() {
        if (!s_sdMtx) s_sdMtx = xSemaphoreCreateMutex();
        xSemaphoreTake(s_sdMtx, portMAX_DELAY);
    }
    ~SdLock() { xSemaphoreGive(s_sdMtx); }
};

static std::string s_mountedRoot;

static std::string rootDir()         { return s_mountedRoot + "/yoto"; }
static std::string coversDir()       { return rootDir() + "/covers160"; }
static std::string detailCoversDir() { return rootDir() + "/covers320"; }
static std::string detailsDir()      { return rootDir() + "/details"; }
static std::string detailsSigPath()  { return rootDir() + "/details.sig"; }
static std::string manifestPath()    { return rootDir() + "/manifest.bin"; }

static const uint8_t kManifestVersion = 9;
static const size_t kMaxManifestFileBytes = 2 * 1024 * 1024;
static bool s_ready = false;

static bool isSafeId(const std::string &id) {
    if (id.empty() || id.size() > 64) return false;
    for (unsigned char c : id) {
        if (!std::isalnum(c) && c != '_' && c != '-') return false;
    }
    return true;
}

static uint32_t crc32Ieee(const uint8_t *data, size_t len) {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (int b = 0; b < 8; b++) {
            uint32_t mask = -(crc & 1u);
            crc = (crc >> 1) ^ (0xEDB88320u & mask);
        }
    }
    return ~crc;
}

static bool ensureDir(const char *p) {
    struct stat st;
    if (stat(p, &st) == 0) return S_ISDIR(st.st_mode);
    return mkdir(p, 0775) == 0;
}

static const size_t kBounceBytes = 4096;
DMA_ATTR static uint8_t s_bounce[kBounceBytes];

static bool readBounced(FILE *f, uint8_t *dst, size_t n) {
    size_t total = 0;
    while (total < n) {
        size_t chunk = std::min(kBounceBytes, n - total);
        size_t got = fread(s_bounce, 1, chunk, f);
        if (got == 0) return false;
        memcpy(dst + total, s_bounce, got);
        total += got;
        if (got < chunk) break;
    }
    return total == n;
}

static bool writeBounced(FILE *f, const uint8_t *src, size_t n) {
    size_t total = 0;
    while (total < n) {
        size_t chunk = std::min(kBounceBytes, n - total);
        memcpy(s_bounce, src + total, chunk);
        size_t wrote = fwrite(s_bounce, 1, chunk, f);
        total += wrote;
        if (wrote < chunk) break;
    }
    return total == n;
}

static long fileSize(const char *path) {
    struct stat st;
    if (stat(path, &st) != 0) return -1;
    return (long)st.st_size;
}

// Atomic write: <path>.tmp -> flush -> fsync -> close -> rename.
static bool writeFileAtomic(const std::string &path, const uint8_t *data, size_t len) {
    std::string tmp = path + ".tmp";
    remove(tmp.c_str());
    FILE *f = fopen(tmp.c_str(), "wb");
    if (!f) return false;
    bool ok = writeBounced(f, data, len);
    if (ok && fflush(f) != 0) ok = false;
    if (ok) {
        int fd = fileno(f);
        if (fd >= 0 && fsync(fd) != 0) {
            ESP_LOGW(TAG, "fsync failed for %s", tmp.c_str());
        }
    }
    if (fclose(f) != 0) ok = false;
    if (!ok) {
        remove(tmp.c_str());
        return false;
    }
    remove(path.c_str());
    return rename(tmp.c_str(), path.c_str()) == 0;
}

bool begin() {
    if (!board_sd_mounted()) {
        s_ready = false;
        ESP_LOGW(TAG, "SD not mounted");
        return false;
    }
    const char *mp = board_sd_mount_point();
    std::string nextRoot = (mp && mp[0]) ? std::string(mp) : std::string(BOARD_SD_MOUNT_POINT);
    SdLock lk;
    if (s_ready && s_mountedRoot == nextRoot) return true;
    s_mountedRoot = nextRoot;
    ensureDir(rootDir().c_str());
    ensureDir(coversDir().c_str());
    ensureDir(detailCoversDir().c_str());
    ensureDir(detailsDir().c_str());
    s_ready = true;
    ESP_LOGI(TAG, "cache ready at %s", rootDir().c_str());
    return true;
}

bool ready() { return s_ready; }

static std::string coverPathIn(const std::string &dir, const std::string &id) {
    return dir + "/" + id + ".565";
}

static bool hasCoverIn(const std::string &dir, const std::string &id) {
    if (!s_ready || !isSafeId(id)) return false;
    SdLock lk;
    return fileSize(coverPathIn(dir, id).c_str()) >= 0;
}

static bool loadCoverIn(const std::string &dir, const std::string &id, uint8_t *buf, size_t buf_bytes) {
    if (!s_ready || !isSafeId(id) || !buf) return false;
    SdLock lk;
    std::string p = coverPathIn(dir, id);
    long sz = fileSize(p.c_str());
    if (sz < 0) return false;
    if (sz != (long)buf_bytes) {
        if (sz == 0 || (buf_bytes == THUMB_BYTES && sz != THUMB_BYTES) ||
            (buf_bytes == DETAIL_COVER_BYTES && sz != DETAIL_COVER_BYTES)) {
            ESP_LOGW(TAG, "removing corrupt cover %s (size=%ld != %u)", p.c_str(), sz, (unsigned)buf_bytes);
            remove(p.c_str());
        }
        return false;
    }
    FILE *f = fopen(p.c_str(), "rb");
    if (!f) return false;
    bool ok = readBounced(f, buf, buf_bytes);
    fclose(f);
    if (!ok) {
        ESP_LOGW(TAG, "removing unreadable cover %s", p.c_str());
        remove(p.c_str());
    }
    return ok;
}

static bool saveCoverIn(const std::string &dir, const std::string &id, const uint8_t *buf, size_t buf_bytes) {
    if (!s_ready || !isSafeId(id) || !buf) return false;
    SdLock lk;
    ensureDir(dir.c_str());
    return writeFileAtomic(coverPathIn(dir, id), buf, buf_bytes);
}

static bool removeFilePath(const std::string &path) {
    return remove(path.c_str()) == 0;
}

bool hasCover(const std::string &id) { return hasCoverIn(coversDir(), id); }
bool loadCover(const std::string &id, uint8_t *buf, size_t buf_bytes) {
    return loadCoverIn(coversDir(), id, buf, buf_bytes);
}
bool saveCover(const std::string &id, const uint8_t *buf, size_t buf_bytes) {
    return saveCoverIn(coversDir(), id, buf, buf_bytes);
}
bool removeCover(const std::string &id) {
    if (!s_ready || !isSafeId(id)) return false;
    SdLock lk;
    return removeFilePath(coverPathIn(coversDir(), id));
}

bool hasDetailCover(const std::string &id) { return hasCoverIn(detailCoversDir(), id); }
bool loadDetailCover(const std::string &id, uint8_t *buf, size_t buf_bytes) {
    return loadCoverIn(detailCoversDir(), id, buf, buf_bytes);
}
bool saveDetailCover(const std::string &id, const uint8_t *buf, size_t buf_bytes) {
    return saveCoverIn(detailCoversDir(), id, buf, buf_bytes);
}
bool removeDetailCover(const std::string &id) {
    if (!s_ready || !isSafeId(id)) return false;
    SdLock lk;
    return removeFilePath(coverPathIn(detailCoversDir(), id));
}

static std::string detailPath(const std::string &id) {
    return detailsDir() + "/" + id + ".json";
}

bool hasDetailJson(const std::string &id) {
    if (!s_ready || !isSafeId(id)) return false;
    SdLock lk;
    long size = fileSize(detailPath(id).c_str());
    return size > 0 && size <= 64 * 1024;
}

bool loadDetailJson(const std::string &id, std::string &outJson) {
    outJson.clear();
    if (!s_ready || !isSafeId(id)) return false;
    SdLock lk;
    std::string p = detailPath(id);
    long size = fileSize(p.c_str());
    if (size <= 0 || size > 64 * 1024) return false;
    FILE *f = fopen(p.c_str(), "rb");
    if (!f) return false;
    outJson.resize((size_t)size);
    bool ok = readBounced(f, (uint8_t *)&outJson[0], (size_t)size);
    fclose(f);
    if (!ok) {
        outJson.clear();
        remove(p.c_str());
    }
    return ok;
}

bool saveDetailJson(const std::string &id, const char *json, size_t len) {
    if (!s_ready || !isSafeId(id) || !json || !len || len > 64 * 1024) return false;
    SdLock lk;
    ensureDir(detailsDir().c_str());
    return writeFileAtomic(detailPath(id), (const uint8_t *)json, len);
}

bool removeDetailJson(const std::string &id) {
    if (!s_ready || !isSafeId(id)) return false;
    SdLock lk;
    return removeFilePath(detailPath(id));
}

bool loadDetailsSignature(std::string &outSignature) {
    outSignature.clear();
    if (!s_ready) return false;
    SdLock lk;
    FILE *f = fopen(detailsSigPath().c_str(), "rb");
    if (!f) return false;
    char buf[65] = {0};
    size_t got = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    if (!got) return false;
    outSignature.assign(buf, got);
    while (!outSignature.empty() &&
           (outSignature.back() == '\n' || outSignature.back() == '\r' || outSignature.back() == ' '))
        outSignature.pop_back();
    return !outSignature.empty();
}

bool saveDetailsSignature(const std::string &signature) {
    if (!s_ready || signature.empty()) return false;
    SdLock lk;
    std::string data = signature + "\n";
    return writeFileAtomic(detailsSigPath(), (const uint8_t *)data.data(), data.size());
}

// ----- manifest (v9 + IEEE CRC32 footer) -----

static void appendByte(std::vector<uint8_t> &buf, uint8_t v) {
    buf.push_back(v);
}

static void appendU16LE(std::vector<uint8_t> &buf, uint16_t v) {
    buf.push_back((uint8_t)(v & 0xFF));
    buf.push_back((uint8_t)((v >> 8) & 0xFF));
}

static void appendU32LE(std::vector<uint8_t> &buf, uint32_t v) {
    buf.push_back((uint8_t)(v & 0xFF));
    buf.push_back((uint8_t)((v >> 8) & 0xFF));
    buf.push_back((uint8_t)((v >> 16) & 0xFF));
    buf.push_back((uint8_t)((v >> 24) & 0xFF));
}

static void appendStr(std::vector<uint8_t> &buf, const std::string &s) {
    uint8_t len = (uint8_t)std::min((size_t)255, s.size());
    buf.push_back(len);
    if (len > 0) {
        buf.insert(buf.end(), s.data(), s.data() + len);
    }
}

static bool readU16LE(const uint8_t *data, size_t end, size_t &off, uint16_t &out) {
    if (off + 2 > end) return false;
    out = (uint16_t)data[off] | ((uint16_t)data[off + 1] << 8);
    off += 2;
    return true;
}

static bool readU32LE(const uint8_t *data, size_t end, size_t &off, uint32_t &out) {
    if (off + 4 > end) return false;
    out = (uint32_t)data[off] | ((uint32_t)data[off + 1] << 8) |
          ((uint32_t)data[off + 2] << 16) | ((uint32_t)data[off + 3] << 24);
    off += 4;
    return true;
}

static bool readStrBuf(const uint8_t *data, size_t end, size_t &off, std::string &out) {
    if (off + 1 > end) return false;
    uint8_t len = data[off++];
    if (off + len > end) return false;
    out.assign((const char *)data + off, len);
    off += len;
    return true;
}

bool saveManifest(const std::string &sig, const std::vector<CardMeta> &cards) {
    if (!s_ready || sig.size() > 255) return false;
    SdLock lk;

    std::vector<uint8_t> payload;
    payload.reserve(64 + cards.size() * 128);
    appendByte(payload, kManifestVersion);
    appendStr(payload, sig);
    uint16_t n = (uint16_t)std::min((size_t)0xFFFF, cards.size());
    appendU16LE(payload, n);
    for (uint16_t i = 0; i < n; i++) {
        const CardMeta &c = cards[i];
        appendStr(payload, c.id);
        appendStr(payload, c.title);
        appendStr(payload, c.author);
        appendStr(payload, c.coverUrl);
        appendStr(payload, c.shareType);
        appendStr(payload, c.playbackType);
        appendStr(payload, c.series);
        appendU16LE(payload, (uint16_t)(int16_t)c.sequenceNumber);
        appendU32LE(payload, (uint32_t)std::max(0, c.duration));
        appendStr(payload, c.addedAt);
        appendStr(payload, c.lastPlayedAt);
    }

    uint32_t crc = crc32Ieee(payload.data(), payload.size());
    appendU32LE(payload, crc);
    return writeFileAtomic(manifestPath(), payload.data(), payload.size());
}

bool loadManifest(std::string &outSig, std::vector<CardMeta> &out) {
    if (!s_ready) return false;
    SdLock lk;
    std::string p = manifestPath();
    long sz = fileSize(p.c_str());
    if (sz < 8 || (size_t)sz > kMaxManifestFileBytes) return false;

    FILE *f = fopen(p.c_str(), "rb");
    if (!f) return false;
    std::vector<uint8_t> raw((size_t)sz);
    bool readOk = readBounced(f, raw.data(), raw.size());
    fclose(f);
    if (!readOk) return false;

    size_t bodyEnd = raw.size() - 4;
    if (raw[0] != kManifestVersion) {
        ESP_LOGW(TAG, "manifest version mismatch (%u != %u), ignoring",
                 (unsigned)raw[0], (unsigned)kManifestVersion);
        return false;
    }

    size_t crcOff = bodyEnd;
    uint32_t storedCrc = 0;
    if (!readU32LE(raw.data(), raw.size(), crcOff, storedCrc)) return false;
    uint32_t calcCrc = crc32Ieee(raw.data(), bodyEnd);
    if (storedCrc != calcCrc) {
        ESP_LOGW(TAG, "manifest CRC mismatch (stored=0x%08lx calc=0x%08lx), ignoring",
                 (unsigned long)storedCrc, (unsigned long)calcCrc);
        return false;
    }

    size_t off = 1;
    std::string sig;
    if (!readStrBuf(raw.data(), bodyEnd, off, sig)) return false;
    uint16_t n = 0;
    if (!readU16LE(raw.data(), bodyEnd, off, n)) return false;

    std::vector<CardMeta> parsed;
    parsed.reserve(n);
    for (uint16_t i = 0; i < n; i++) {
        CardMeta m;
        uint16_t seqRaw = 0;
        uint32_t durRaw = 0;
        if (!readStrBuf(raw.data(), bodyEnd, off, m.id) ||
            !readStrBuf(raw.data(), bodyEnd, off, m.title) ||
            !readStrBuf(raw.data(), bodyEnd, off, m.author) ||
            !readStrBuf(raw.data(), bodyEnd, off, m.coverUrl) ||
            !readStrBuf(raw.data(), bodyEnd, off, m.shareType) ||
            !readStrBuf(raw.data(), bodyEnd, off, m.playbackType) ||
            !readStrBuf(raw.data(), bodyEnd, off, m.series) ||
            !readU16LE(raw.data(), bodyEnd, off, seqRaw) ||
            !readU32LE(raw.data(), bodyEnd, off, durRaw) ||
            !readStrBuf(raw.data(), bodyEnd, off, m.addedAt) ||
            !readStrBuf(raw.data(), bodyEnd, off, m.lastPlayedAt)) {
            return false;
        }
        m.sequenceNumber = (int16_t)seqRaw;
        m.duration = (int)durRaw;
        if (!m.id.empty()) parsed.push_back(std::move(m));
    }
    if (off != bodyEnd) return false;

    outSig = std::move(sig);
    out = std::move(parsed);
    return true;
}

static size_t pruneDir(const std::string &dirPath, const char *ext,
                       const std::unordered_set<std::string> &valid) {
    DIR *dir = opendir(dirPath.c_str());
    if (!dir) return 0;
    const size_t extLen = strlen(ext);
    std::vector<std::string> toDelete;
    struct dirent *e;
    while ((e = readdir(dir)) != nullptr) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
        std::string name(e->d_name);
        if (name.size() <= extLen || name.compare(name.size() - extLen, extLen, ext) != 0) continue;
        std::string stem = name.substr(0, name.size() - extLen);
        if (valid.find(stem) == valid.end()) {
            toDelete.push_back(dirPath + "/" + name);
        }
    }
    closedir(dir);

    size_t removed = 0;
    for (const auto &p : toDelete) {
        if (remove(p.c_str()) == 0) removed++;
    }
    return removed;
}

size_t pruneOrphans(const std::vector<std::string> &validIds) {
    if (!s_ready || validIds.empty()) return 0;
    SdLock lk;
    std::unordered_set<std::string> valid;
    valid.reserve(validIds.size() * 2 + 1);
    for (const auto &id : validIds) {
        if (isSafeId(id)) valid.insert(id);
    }
    if (valid.empty()) return 0;
    size_t removed = 0;
    removed += pruneDir(coversDir(), ".565", valid);
    removed += pruneDir(detailCoversDir(), ".565", valid);
    removed += pruneDir(detailsDir(), ".json", valid);
    if (removed > 0) {
        ESP_LOGI(TAG, "pruned %u orphan cache files", (unsigned)removed);
    }
    return removed;
}

static void sumDirFiles(const char *dirPath, uint32_t &count, uint64_t &bytes) {
    DIR *dir = opendir(dirPath);
    if (!dir) return;
    struct dirent *e;
    while ((e = readdir(dir)) != nullptr) {
        if (e->d_type == DT_DIR) continue;
        std::string full = std::string(dirPath) + "/" + e->d_name;
        long sz = fileSize(full.c_str());
        if (sz > 0) { count++; bytes += (uint64_t)sz; }
    }
    closedir(dir);
}

bool stats(Stats &out) {
    out = {};
    if (!s_ready) return false;
    SdLock lk;
    out.manifestPresent = fileSize(manifestPath().c_str()) >= 0;
    sumDirFiles(coversDir().c_str(), out.coverCount, out.coverBytes);
    sumDirFiles(detailCoversDir().c_str(), out.detailCoverCount, out.coverBytes);
    board_sd_space(&out.totalMB, &out.freeMB);
    return true;
}

static void removeDirContents(const char *dirPath) {
    DIR *dir = opendir(dirPath);
    if (!dir) return;
    struct dirent *e;
    while ((e = readdir(dir)) != nullptr) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
        std::string full = std::string(dirPath) + "/" + e->d_name;
        remove(full.c_str());
    }
    closedir(dir);
}

bool purge() {
    if (!s_ready) return false;
    SdLock lk;
    std::string cDir = coversDir();
    std::string dCovDir = detailCoversDir();
    std::string dDir = detailsDir();
    std::string rDir = rootDir();
    removeDirContents(cDir.c_str());
    removeDirContents(dCovDir.c_str());
    removeDirContents(dDir.c_str());
    remove(manifestPath().c_str());
    remove(detailsSigPath().c_str());
    rmdir(dDir.c_str());
    rmdir(dCovDir.c_str());
    rmdir(cDir.c_str());
    rmdir(rDir.c_str());
    ensureDir(rDir.c_str());
    ensureDir(cDir.c_str());
    ensureDir(dCovDir.c_str());
    ensureDir(dDir.c_str());
    return true;
}

}  // namespace sdcache
