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

static const char *kRoot           = BOARD_SD_MOUNT_POINT "/yoto";
static const char *kCoversDir      = BOARD_SD_MOUNT_POINT "/yoto/covers160";
static const char *kDetailCovDir   = BOARD_SD_MOUNT_POINT "/yoto/covers320";
static const char *kDetailsDir     = BOARD_SD_MOUNT_POINT "/yoto/details";
static const char *kDetailsSigPath = BOARD_SD_MOUNT_POINT "/yoto/details.sig";
static const char *kManifestPath   = BOARD_SD_MOUNT_POINT "/yoto/manifest.bin";

static const uint8_t kManifestVersion = 8;
static bool s_ready = false;

static bool ensureDir(const char *p) {
    struct stat st;
    if (stat(p, &st) == 0) return S_ISDIR(st.st_mode);
    return mkdir(p, 0775) == 0;
}

static const size_t kBounceBytes = 4096;

static bool readBounced(FILE *f, uint8_t *dst, size_t n) {
    uint8_t bounce[kBounceBytes];
    size_t total = 0;
    while (total < n) {
        size_t chunk = std::min(kBounceBytes, n - total);
        size_t got = fread(bounce, 1, chunk, f);
        if (got == 0) return false;
        memcpy(dst + total, bounce, got);
        total += got;
        if (got < chunk) break;
    }
    return total == n;
}

static bool writeBounced(FILE *f, const uint8_t *src, size_t n) {
    uint8_t bounce[kBounceBytes];
    size_t total = 0;
    while (total < n) {
        size_t chunk = std::min(kBounceBytes, n - total);
        memcpy(bounce, src + total, chunk);
        size_t wrote = fwrite(bounce, 1, chunk, f);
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
    if (s_ready) return true;
    if (!board_sd_mounted()) {
        ESP_LOGW(TAG, "SD not mounted");
        return false;
    }
    SdLock lk;
    ensureDir(kRoot);
    ensureDir(kCoversDir);
    ensureDir(kDetailCovDir);
    ensureDir(kDetailsDir);
    s_ready = true;
    ESP_LOGI(TAG, "cache ready at %s", kRoot);
    return true;
}

bool ready() { return s_ready; }

static std::string coverPathIn(const char *dir, const std::string &id) {
    return std::string(dir) + "/" + id + ".565";
}

static bool hasCoverIn(const char *dir, const std::string &id) {
    if (!s_ready || id.empty()) return false;
    SdLock lk;
    return fileSize(coverPathIn(dir, id).c_str()) >= 0;
}

static bool loadCoverIn(const char *dir, const std::string &id, uint8_t *buf, size_t buf_bytes) {
    if (!s_ready || id.empty() || !buf) return false;
    SdLock lk;
    std::string p = coverPathIn(dir, id);
    if (fileSize(p.c_str()) != (long)buf_bytes) return false;
    FILE *f = fopen(p.c_str(), "rb");
    if (!f) return false;
    bool ok = readBounced(f, buf, buf_bytes);
    fclose(f);
    return ok;
}

static bool saveCoverIn(const char *dir, const std::string &id, const uint8_t *buf, size_t buf_bytes) {
    if (!s_ready || id.empty() || !buf) return false;
    SdLock lk;
    ensureDir(dir);
    return writeFileAtomic(coverPathIn(dir, id), buf, buf_bytes);
}

bool hasCover(const std::string &id) { return hasCoverIn(kCoversDir, id); }
bool loadCover(const std::string &id, uint8_t *buf, size_t buf_bytes) {
    return loadCoverIn(kCoversDir, id, buf, buf_bytes);
}
bool saveCover(const std::string &id, const uint8_t *buf, size_t buf_bytes) {
    return saveCoverIn(kCoversDir, id, buf, buf_bytes);
}

bool hasDetailCover(const std::string &id) { return hasCoverIn(kDetailCovDir, id); }
bool loadDetailCover(const std::string &id, uint8_t *buf, size_t buf_bytes) {
    return loadCoverIn(kDetailCovDir, id, buf, buf_bytes);
}
bool saveDetailCover(const std::string &id, const uint8_t *buf, size_t buf_bytes) {
    return saveCoverIn(kDetailCovDir, id, buf, buf_bytes);
}

static std::string detailPath(const std::string &id) {
    return std::string(kDetailsDir) + "/" + id + ".json";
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
    if (!ok) outJson.clear();
    return ok;
}

bool saveDetailJson(const std::string &id, const char *json, size_t len) {
    if (!s_ready || id.empty() || !json || !len || len > 64 * 1024) return false;
    SdLock lk;
    ensureDir(kDetailsDir);
    return writeFileAtomic(detailPath(id), (const uint8_t *)json, len);
}

bool loadDetailsSignature(std::string &outSignature) {
    outSignature.clear();
    if (!s_ready) return false;
    SdLock lk;
    FILE *f = fopen(kDetailsSigPath, "rb");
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
    return writeFileAtomic(kDetailsSigPath, (const uint8_t *)data.data(), data.size());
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
    std::string tmp = std::string(kManifestPath) + ".tmp";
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
    remove(kManifestPath);
    return rename(tmp.c_str(), kManifestPath) == 0;
}

bool loadManifest(std::string &outSig, std::vector<CardMeta> &out) {
    if (!s_ready) return false;
    SdLock lk;
    FILE *f = fopen(kManifestPath, "rb");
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
    out.manifestPresent = fileSize(kManifestPath) >= 0;
    sumDirFiles(kCoversDir, out.coverCount, out.coverBytes);
    sumDirFiles(kDetailCovDir, out.detailCoverCount, out.coverBytes);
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
    removeDirContents(kCoversDir);
    removeDirContents(kDetailCovDir);
    removeDirContents(kDetailsDir);
    remove(kManifestPath);
    remove(kDetailsSigPath);
    rmdir(kDetailsDir);
    rmdir(kDetailCovDir);
    rmdir(kCoversDir);
    rmdir(kRoot);
    ensureDir(kRoot);
    ensureDir(kCoversDir);
    ensureDir(kDetailCovDir);
    ensureDir(kDetailsDir);
    return true;
}

}  // namespace sdcache
