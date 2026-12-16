// sd_cache.cpp — SD-backed cover/manifest cache over ESP-IDF VFS-FAT.
// Port of the S3 SdFat implementation to POSIX stdio. The SDMMC driver DMAs
// from internal RAM; we stage through a small stack bounce buffer so callers
// can pass PSRAM pointers safely.
#include "sd_cache.h"

#include <cstdio>
#include <cstring>
#include <sys/stat.h>
#include <sys/types.h>
#include <dirent.h>
#include <unistd.h>
#include <algorithm>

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

static const uint8_t kManifestVersion = 8;
static bool s_ready = false;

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

// Atomic write: <path>.tmp then rename.
static bool writeFileAtomic(const std::string &path, const uint8_t *data, size_t len) {
    std::string tmp = path + ".tmp";
    remove(tmp.c_str());
    FILE *f = fopen(tmp.c_str(), "wb");
    if (!f) return false;
    bool ok = writeBounced(f, data, len);
    fclose(f);
    if (!ok) { remove(tmp.c_str()); return false; }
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
    if (!s_ready || id.empty()) return false;
    SdLock lk;
    return fileSize(coverPathIn(dir, id).c_str()) >= 0;
}

static bool loadCoverIn(const std::string &dir, const std::string &id, uint8_t *buf, size_t buf_bytes) {
    if (!s_ready || id.empty() || !buf) return false;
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
    if (!s_ready || id.empty() || !buf) return false;
    SdLock lk;
    ensureDir(dir.c_str());
    return writeFileAtomic(coverPathIn(dir, id), buf, buf_bytes);
}

bool hasCover(const std::string &id) { return hasCoverIn(coversDir(), id); }
bool loadCover(const std::string &id, uint8_t *buf, size_t buf_bytes) {
    return loadCoverIn(coversDir(), id, buf, buf_bytes);
}
bool saveCover(const std::string &id, const uint8_t *buf, size_t buf_bytes) {
    return saveCoverIn(coversDir(), id, buf, buf_bytes);
}

bool hasDetailCover(const std::string &id) { return hasCoverIn(detailCoversDir(), id); }
bool loadDetailCover(const std::string &id, uint8_t *buf, size_t buf_bytes) {
    return loadCoverIn(detailCoversDir(), id, buf, buf_bytes);
}
bool saveDetailCover(const std::string &id, const uint8_t *buf, size_t buf_bytes) {
    return saveCoverIn(detailCoversDir(), id, buf, buf_bytes);
}

static std::string detailPath(const std::string &id) {
    return detailsDir() + "/" + id + ".json";
}

bool hasDetailJson(const std::string &id) {
    if (!s_ready || id.empty()) return false;
    SdLock lk;
    long size = fileSize(detailPath(id).c_str());
    return size > 0 && size <= 64 * 1024;
}

bool loadDetailJson(const std::string &id, std::string &outJson) {
    outJson.clear();
    if (!s_ready || id.empty()) return false;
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
    if (!s_ready || id.empty() || !json || !len || len > 64 * 1024) return false;
    SdLock lk;
    ensureDir(detailsDir().c_str());
    return writeFileAtomic(detailPath(id), (const uint8_t *)json, len);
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

// ----- manifest (v8) -----

static bool writeStr(FILE *f, const std::string &s) {
    uint8_t len = (uint8_t)std::min((size_t)255, s.size());
    if (fwrite(&len, 1, 1, f) != 1) return false;
    if (len && fwrite(s.data(), 1, len, f) != len) return false;
    return true;
}

static bool readStr(FILE *f, std::string &out) {
    uint8_t len = 0;
    if (fread(&len, 1, 1, f) != 1) return false;
    char buf[256];
    if (len > 0 && fread(buf, 1, len, f) != len) return false;
    out.assign(buf, len);
    return true;
}

bool saveManifest(const std::string &sig, const std::vector<CardMeta> &cards) {
    if (!s_ready || sig.size() > 255) return false;
    SdLock lk;
    std::string mpath = manifestPath();
    std::string tmp = mpath + ".tmp";
    remove(tmp.c_str());
    FILE *f = fopen(tmp.c_str(), "wb");
    if (!f) return false;

    bool ok = true;
    ok = ok && fwrite(&kManifestVersion, 1, 1, f) == 1;
    ok = ok && writeStr(f, sig);
    uint16_t n = (uint16_t)std::min((size_t)0xFFFF, cards.size());
    uint8_t nb[2] = { (uint8_t)(n & 0xFF), (uint8_t)(n >> 8) };
    ok = ok && fwrite(nb, 1, 2, f) == 2;
    for (uint16_t i = 0; ok && i < n; i++) {
        const CardMeta &c = cards[i];
        ok = ok && writeStr(f, c.id) && writeStr(f, c.title) && writeStr(f, c.author) &&
             writeStr(f, c.coverUrl) && writeStr(f, c.shareType) &&
             writeStr(f, c.playbackType) && writeStr(f, c.series);
        int16_t seq = (int16_t)c.sequenceNumber;
        uint8_t sb[2] = { (uint8_t)(seq & 0xFF), (uint8_t)((uint16_t)seq >> 8) };
        ok = ok && fwrite(sb, 1, 2, f) == 2;
        uint32_t dur = (uint32_t)std::max(0, c.duration);
        uint8_t db[4] = { (uint8_t)(dur & 0xFF), (uint8_t)(dur >> 8),
                          (uint8_t)(dur >> 16), (uint8_t)(dur >> 24) };
        ok = ok && fwrite(db, 1, 4, f) == 4;
        ok = ok && writeStr(f, c.addedAt) && writeStr(f, c.lastPlayedAt);
    }
    fclose(f);
    if (!ok) { remove(tmp.c_str()); return false; }
    remove(mpath.c_str());
    return rename(tmp.c_str(), mpath.c_str()) == 0;
}

bool loadManifest(std::string &outSig, std::vector<CardMeta> &out) {
    if (!s_ready) return false;
    SdLock lk;
    FILE *f = fopen(manifestPath().c_str(), "rb");
    if (!f) return false;

    uint8_t version = 0;
    if (fread(&version, 1, 1, f) != 1 || version != kManifestVersion) {
        fclose(f);
        ESP_LOGW(TAG, "manifest version mismatch (%u != %u), ignoring", version, kManifestVersion);
        return false;
    }
    if (!readStr(f, outSig)) { fclose(f); return false; }
    uint8_t nb[2];
    if (fread(nb, 1, 2, f) != 2) { fclose(f); return false; }
    uint16_t n = nb[0] | (nb[1] << 8);
    out.clear();
    out.reserve(n);
    for (uint16_t i = 0; i < n; i++) {
        CardMeta m;
        if (!readStr(f, m.id) || !readStr(f, m.title) || !readStr(f, m.author) ||
            !readStr(f, m.coverUrl) || !readStr(f, m.shareType) ||
            !readStr(f, m.playbackType) || !readStr(f, m.series)) {
            fclose(f);
            return false;
        }
        uint8_t sb[2];
        if (fread(sb, 1, 2, f) != 2) { fclose(f); return false; }
        m.sequenceNumber = (int16_t)(sb[0] | (sb[1] << 8));
        uint8_t db[4];
        if (fread(db, 1, 4, f) != 4) { fclose(f); return false; }
        m.duration = (int)((uint32_t)db[0] | ((uint32_t)db[1] << 8) |
                           ((uint32_t)db[2] << 16) | ((uint32_t)db[3] << 24));
        if (!readStr(f, m.addedAt) || !readStr(f, m.lastPlayedAt)) { fclose(f); return false; }
        if (!m.id.empty()) out.push_back(std::move(m));
    }
    fclose(f);
    return true;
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
