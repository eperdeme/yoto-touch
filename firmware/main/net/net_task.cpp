// net_task.cpp — Core-0 network worker: WiFi, SNTP, OAuth device flow,
// library sync, cover downloads, and player commands.
#include "net_task.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <ctime>
#include <unordered_map>
#include <unordered_set>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"

#include "app/app_state.h"
#include "app/config.h"
#include "app/device_config.h"
#include "app/psram.h"
#include "board/board.h"
#include "net/http_util.h"
#include "net/ota_update.h"
#include "net/yoto_api.h"
#include "storage/sd_cache.h"

static const char *TAG = "net_task";

enum NetCmd : uint8_t {
    NET_WAKE = 0,
    NET_PLAY,
    NET_PAUSE,
    NET_RESUME,
    NET_STOP,
    NET_VOLUME,
    NET_SET_DEVICE,
    NET_FETCH_DEVICES,
    NET_FETCH_DEVICE_STATE,
    NET_FETCH_MANIFEST,
    NET_FETCH_DETAIL,
    NET_FETCH_DETAIL_COVER,
    NET_DUMP_CONTENT,
    NET_DUMP_LIBRARY,
    NET_SIGN_OUT,
    NET_OTA_CHECK,
    NET_OTA_INSTALL,
};

struct NetRequest {
    NetCmd cmd;
    int intArg;
    char strArg[128];
    char strArg2[64];
};

static QueueHandle_t s_ctrlQueue = nullptr;
static TaskHandle_t  s_taskHandle = nullptr;
static SemaphoreHandle_t s_mboxMtx = nullptr;

// Coalescing single-slot background targets (never block or overflow s_ctrlQueue)
static std::atomic<int> s_wantedPage{-1};
static std::atomic<int> s_wantedFillIdx{-1};
static std::atomic<uint32_t> s_wantedCoversGen{0};
static uint32_t s_handledCoversGen = 0;

// Mailboxes protected by s_mboxMtx
static std::vector<std::string> s_wantedCoverIds;
static bool s_coversReady = false;
static bool s_coversDone = false;

static bool s_statusDirty = false;
static std::string s_statusText;

static bool s_authActive = false;
static std::string s_authCode;
static std::string s_authUri;
static std::atomic<bool> s_needsSetup{false};

static bool s_manifestReady = false;
static bool s_manifestOk = false;
static std::vector<CardMeta> s_manifestCards;
static std::vector<std::string> s_invalidatedCovers;

static bool s_pageReady = false;
static int  s_pageNum = -1;

static bool s_detailReady = false;
static std::string s_detailId;
static YotoCardDetail s_detailResult;

static bool s_detailCoverReady = false;
static bool s_detailCoverOk = false;
static std::string s_detailCoverId;
static uint8_t *s_detailCoverPixels = nullptr;

static bool s_devicesReady = false;
static bool s_devicesOk = false;
static std::vector<YotoDevice> s_devices;

static bool s_devStateReady = false;
static bool s_devStateOk = false;
static YotoDeviceState s_devState;

static bool s_cacheFillReady = false;
static int  s_cacheFillIndex = -1;
static bool s_cacheFillSaved = false;

static bool s_toastReady = false;
static NetToast s_toast;

static std::atomic<bool> s_otaInProgress{false};
static std::atomic<bool> s_netTaskAlive{false};
static bool s_otaStatusReady = false;
static NetOtaStatus s_otaStatus;
static std::string s_otaCheckUrl;
static bool s_otaCheckAllowPrerelease = false;
static std::string s_otaPendingUrl;
static std::string s_otaPendingVersion;
static std::string s_otaPendingSha256;

static std::atomic<int> s_dumpSeq{0};
static int s_dumpDoneSeq = 0;
static bool s_dumpOk = false;
static std::string s_dumpJson;

static std::atomic<uint32_t> s_bgFillGeneration{0};
static std::atomic<int> s_bgFillLastPage{-1};
static std::atomic<bool> s_bgFillDone{false};

static void postStatus(const char *msg) {
    if (!s_mboxMtx) return;
    xSemaphoreTake(s_mboxMtx, portMAX_DELAY);
    s_statusText = msg ? msg : "";
    s_statusDirty = true;
    xSemaphoreGive(s_mboxMtx);
}

static void postToast(bool isError, const std::string &msg, bool refreshDeviceState = false) {
    if (!s_mboxMtx) return;
    xSemaphoreTake(s_mboxMtx, portMAX_DELAY);
    s_toast.isError = isError;
    s_toast.message = msg;
    s_toast.refreshDeviceState = refreshDeviceState;
    s_toastReady = true;
    xSemaphoreGive(s_mboxMtx);
}

static void postCmdFailureToast(const char *actionLabel) {
    if (!board_wifi_connected()) {
        postToast(true, "Offline - check WiFi", true);
        return;
    }
    std::string dev = yotoGetDeviceName();
    if (!dev.empty()) {
        postToast(true, std::string(actionLabel) + " failed - check " + dev, true);
    } else {
        postToast(true, std::string(actionLabel) + " failed - check player", true);
    }
}

static void setAuthPrompt(bool active, const std::string &code = "", const std::string &uri = "") {
    if (!s_mboxMtx) return;
    xSemaphoreTake(s_mboxMtx, portMAX_DELAY);
    s_authActive = active;
    s_authCode = code;
    s_authUri = uri;
    xSemaphoreGive(s_mboxMtx);
}

static bool runDeviceFlow() {
    DeviceCodeResult dc = yotoStartDeviceFlow();
    if (!dc.ok) {
        postStatus("Pairing failed - retrying...");
        return false;
    }

    std::string uri = !dc.verificationUriComplete.empty()
                          ? dc.verificationUriComplete
                          : dc.verificationUri;
    setAuthPrompt(true, dc.userCode, uri);
    postStatus("Pair with Yoto account");

    int interval = std::max(1, dc.interval);
    int elapsed = 0;
    while (elapsed < dc.expiresIn) {
        vTaskDelay(pdMS_TO_TICKS(interval * 1000));
        elapsed += interval;
        std::string r = yotoPollDeviceFlow(dc.deviceCode);
        if (r == "authorized") {
            setAuthPrompt(false);
            return true;
        }
        if (r == "slow_down") {
            interval += 5;
            continue;
        }
        if (r == "expired" || r == "error") {
            setAuthPrompt(false);
            return false;
        }
    }
    setAuthPrompt(false);
    return false;
}

static void syncLibraryNow() {
    postStatus("Syncing library...");
    YotoCardList cards;
    bool ok = yotoFetchLibrary(cards);
    std::vector<CardMeta> metas;
    std::vector<std::string> invalidated;
    if (ok) {
        std::unordered_map<std::string, std::string> prevCoverUrls;
        app_state_lock();
        prevCoverUrls.reserve(g_app.libraryCards.size() * 2 + 1);
        for (const auto &c : g_app.libraryCards) {
            if (!c.id.empty()) prevCoverUrls[c.id] = c.coverUrl;
        }
        app_state_unlock();

        metas.reserve(cards.size());
        std::vector<std::string> validIds;
        validIds.reserve(cards.size());
        for (const YotoCard &c : cards) {
            CardMeta m;
            m.id = c.cardId;
            m.title = c.title;
            m.author = c.author;
            m.coverUrl = c.coverUrl;
            m.shareType = c.shareType;
            m.playbackType = c.playbackType;
            m.series = c.series;
            m.sequenceNumber = c.sequenceNumber;
            m.duration = c.duration;
            m.addedAt = c.addedAt;
            m.lastPlayedAt = c.lastPlayedAt;

            auto pit = prevCoverUrls.find(m.id);
            if (pit != prevCoverUrls.end() && pit->second != m.coverUrl) {
                sdcache::removeCover(m.id);
                sdcache::removeDetailCover(m.id);
                invalidated.push_back(m.id);
            }
            validIds.push_back(m.id);
            metas.push_back(std::move(m));
        }
        sdcache::saveManifest("p4-v10", metas);
        sdcache::pruneOrphans(validIds);
    }

    xSemaphoreTake(s_mboxMtx, portMAX_DELAY);
    s_manifestCards = std::move(metas);
    if (!invalidated.empty()) {
        s_invalidatedCovers.insert(s_invalidatedCovers.end(),
                                   invalidated.begin(), invalidated.end());
    }
    s_manifestOk = ok;
    s_manifestReady = true;
    xSemaphoreGive(s_mboxMtx);

    if (ok) {
        s_bgFillLastPage.store(-1);
        s_bgFillGeneration.fetch_add(1);
        s_bgFillDone.store(false);
    }
}

static void syncDevicesAndState() {
    std::vector<YotoDevice> devs;
    bool ok = yotoListDevices(devs);
    xSemaphoreTake(s_mboxMtx, portMAX_DELAY);
    s_devices = std::move(devs);
    s_devicesOk = ok;
    s_devicesReady = true;
    xSemaphoreGive(s_mboxMtx);

    if (ok) {
        YotoDeviceState st;
        bool stOk = yotoFetchDeviceState(st);
        xSemaphoreTake(s_mboxMtx, portMAX_DELAY);
        s_devState = st;
        s_devStateOk = stOk;
        s_devStateReady = true;
        xSemaphoreGive(s_mboxMtx);
    }
}

static bool loadOrDownloadThumb(const std::string &id, const std::string &url) {
    if (id.empty() || cover_cache_has(id) || cover_cache_is_no_cover(id)) {
        return false;
    }

    uint8_t *rgb = nullptr;
    if (sdcache::hasCover(id)) {
        rgb = psram_alloc_aligned64(THUMB_BYTES);
        if (rgb) {
            if (sdcache::loadCover(id, rgb, THUMB_BYTES)) {
                psram_sync_c2m(rgb, THUMB_BYTES);
            } else {
                heap_caps_free(rgb);
                rgb = nullptr;
            }
        }
    }

    bool netAttempted = false;
    if (!rgb && !url.empty() && board_wifi_connected()) {
        netAttempted = true;
        if (yotoDownloadCover(url, &rgb, THUMB_SIZE)) {
            sdcache::saveCover(id, rgb, THUMB_BYTES);
        }
    }

    if (rgb) {
        cover_cache_insert(id, rgb);  // takes ownership
        return true;
    }
    if (url.empty() || netAttempted) {
        cover_cache_mark_no_cover(id);
    }
    return false;
}

static void fetchRequestedCovers() {
    struct Job {
        std::string id;
        std::string url;
    };

    uint32_t gen = s_wantedCoversGen.load();
    std::vector<std::string> ids;
    xSemaphoreTake(s_mboxMtx, portMAX_DELAY);
    ids = s_wantedCoverIds;
    xSemaphoreGive(s_mboxMtx);

    if (ids.empty()) {
        if (s_wantedCoversGen.load() == gen) {
            s_handledCoversGen = gen;
        }
        return;
    }

    std::vector<Job> jobs;
    jobs.reserve(ids.size());
    app_state_lock();
    for (const std::string &id : ids) {
        const CardMeta *c = app_state_find_card(id);
        if (c) {
            jobs.push_back({c->id, c->coverUrl});
        }
    }
    app_state_unlock();

    for (const Job &job : jobs) {
        if (uxQueueMessagesWaiting(s_ctrlQueue) > 0 ||
            s_wantedCoversGen.load() != gen ||
            s_otaInProgress.load()) {
            return;
        }

        if (loadOrDownloadThumb(job.id, job.url)) {
            xSemaphoreTake(s_mboxMtx, portMAX_DELAY);
            s_coversReady = true;
            xSemaphoreGive(s_mboxMtx);
        }
        vTaskDelay(1);
    }

    if (s_wantedCoversGen.load() == gen) {
        s_handledCoversGen = gen;
        xSemaphoreTake(s_mboxMtx, portMAX_DELAY);
        if (s_wantedCoversGen.load() == gen) {
            s_wantedCoverIds.clear();
            s_coversReady = true;
            s_coversDone = true;
        }
        xSemaphoreGive(s_mboxMtx);
    }
}

static void fetchPageCovers(int page) {
    struct Job {
        std::string id;
        std::string url;
    };
    Job jobs[PAGE_SIZE];
    int count = 0;

    int start = page * PAGE_SIZE;
    app_state_lock();
    for (int i = 0; i < PAGE_SIZE; i++) {
        const CardMeta *c = app_state_visible_card(start + i);
        if (!c) break;
        jobs[count++] = {c->id, c->coverUrl};
    }
    app_state_unlock();

    bool preempted = false;
    for (int i = 0; i < count; i++) {
        // Yield immediately if an interactive control command or newer page request arrived.
        if (uxQueueMessagesWaiting(s_ctrlQueue) > 0 || s_wantedPage.load() != page) {
            preempted = true;
            break;
        }

        loadOrDownloadThumb(jobs[i].id, jobs[i].url);
        vTaskDelay(1);
    }

    if (preempted) return;

    int expected = page;
    s_wantedPage.compare_exchange_strong(expected, -1);

    xSemaphoreTake(s_mboxMtx, portMAX_DELAY);
    s_pageNum = page;
    s_pageReady = true;
    xSemaphoreGive(s_mboxMtx);
}

static bool fillOneCover(int index) {
    std::string cardId;
    std::string coverUrl;
    app_state_lock();
    if (index >= 0 && index < (int)g_app.libraryCards.size()) {
        cardId = g_app.libraryCards[index].id;
        coverUrl = g_app.libraryCards[index].coverUrl;
    }
    app_state_unlock();

    if (cardId.empty() || coverUrl.empty() || sdcache::hasCover(cardId)) return false;
    if (!board_wifi_connected()) return false;

    uint8_t *rgb = nullptr;
    if (!yotoDownloadCover(coverUrl, &rgb, THUMB_SIZE)) return false;
    bool saved = sdcache::saveCover(cardId, rgb, THUMB_BYTES);
    if (saved && cover_cache_count() < COVER_CACHE_MAX_RESIDENT && !cover_cache_has(cardId)) {
        cover_cache_insert(cardId, rgb);  // transfers ownership into 240-cover PSRAM cache
    } else {
        heap_caps_free(rgb);
    }
    return saved;
}

static void warmOneVisibleCoverOnCore0() {
    static uint32_t lastGen = 0;
    static int pos = 0;
    static int checked = 0;
    static int libPos = 0;

    uint32_t gen = s_bgFillGeneration.load();
    if (gen != lastGen) {
        lastGen = gen;
        pos = 0;
        checked = 0;
        libPos = 0;
    }

    int targetLibIdx = -1;
    std::string cardId;
    std::string coverUrl;
    int visCount = 0;
    int libCount = 0;

    app_state_lock();
    visCount = (int)g_app.visibleCardIdx.size();
    libCount = (int)g_app.libraryCards.size();
    if (visCount > 0 && checked < visCount) {
        int startVis = (g_app.currentPage * PAGE_SIZE) % visCount;
        int offset = (startVis + pos) % visCount;
        int idx = g_app.visibleCardIdx[offset];
        if (idx >= 0 && idx < libCount) {
            targetLibIdx = idx;
            cardId = g_app.libraryCards[idx].id;
            coverUrl = g_app.libraryCards[idx].coverUrl;
        }
        pos = (pos + 1) % visCount;
        checked++;
    } else if (libPos < libCount) {
        targetLibIdx = libPos;
        cardId = g_app.libraryCards[libPos].id;
        coverUrl = g_app.libraryCards[libPos].coverUrl;
        libPos++;
    }
    app_state_unlock();

    if (libCount <= 0) {
        s_bgFillDone.store(true);
        return;
    }

    if (targetLibIdx >= 0 && !cardId.empty() && !coverUrl.empty() && !sdcache::hasCover(cardId)) {
        if (fillOneCover(targetLibIdx)) {
            xSemaphoreTake(s_mboxMtx, portMAX_DELAY);
            s_cacheFillIndex = targetLibIdx;
            s_cacheFillSaved = true;
            s_cacheFillReady = true;
            xSemaphoreGive(s_mboxMtx);
        }
    }

    if (checked >= visCount && libPos >= libCount) {
        s_bgFillDone.store(true);
    } else {
        vTaskDelay(1);
    }
}

static void handleCommand(const NetRequest &req) {
    switch (req.cmd) {
    case NET_WAKE:
        break;
    case NET_PLAY:
        if (!board_wifi_connected() || !yotoPlayCard(req.strArg, req.strArg2)) {
            postCmdFailureToast("Play");
        }
        break;
    case NET_PAUSE:
        if (!board_wifi_connected() || !yotoPause()) {
            postCmdFailureToast("Pause");
        }
        break;
    case NET_RESUME:
        if (!board_wifi_connected() || !yotoResume()) {
            postCmdFailureToast("Resume");
        }
        break;
    case NET_STOP:
        if (!board_wifi_connected() || !yotoStop()) {
            postCmdFailureToast("Stop");
        }
        break;
    case NET_VOLUME:
        if (!board_wifi_connected() || !yotoSetVolume(req.intArg)) {
            postCmdFailureToast("Volume");
        }
        break;
    case NET_SET_DEVICE:
        yotoSetDevice(req.strArg, req.strArg2);
        if (board_wifi_connected()) {
            YotoDeviceState st;
            bool ok = yotoFetchDeviceState(st);
            xSemaphoreTake(s_mboxMtx, portMAX_DELAY);
            s_devState = st;
            s_devStateOk = ok;
            s_devStateReady = true;
            xSemaphoreGive(s_mboxMtx);
        }
        break;
    case NET_FETCH_DEVICES:
        if (board_wifi_connected()) syncDevicesAndState();
        break;
    case NET_FETCH_DEVICE_STATE:
        if (board_wifi_connected()) {
            YotoDeviceState st;
            bool ok = yotoFetchDeviceState(st);
            xSemaphoreTake(s_mboxMtx, portMAX_DELAY);
            s_devState = st;
            s_devStateOk = ok;
            s_devStateReady = true;
            xSemaphoreGive(s_mboxMtx);
        }
        break;
    case NET_FETCH_MANIFEST:
        if (board_wifi_connected()) {
            syncLibraryNow();
        } else {
            postStatus("Offline cache");
            postToast(true, "Offline - showing cached cards");
        }
        break;
    case NET_FETCH_DETAIL: {
        YotoCardDetail detail;
        if (yotoFetchCardDetail(req.strArg, detail)) {
            xSemaphoreTake(s_mboxMtx, portMAX_DELAY);
            s_detailResult = std::move(detail);
            s_detailId = req.strArg;
            s_detailReady = true;
            xSemaphoreGive(s_mboxMtx);
        }
        break;
    }
    case NET_FETCH_DETAIL_COVER: {
        std::string cardId(req.strArg);
        std::string coverUrl;
        app_state_lock();
        const CardMeta *card = app_state_find_card(cardId);
        if (card) coverUrl = card->coverUrl;
        app_state_unlock();

        uint8_t *pixels = nullptr;
        bool ok = false;
        if (sdcache::hasDetailCover(cardId)) {
            pixels = psram_alloc_aligned64(DETAIL_COVER_BYTES);
            if (pixels && sdcache::loadDetailCover(cardId, pixels, DETAIL_COVER_BYTES)) {
                psram_sync_c2m(pixels, DETAIL_COVER_BYTES);
                ok = true;
            } else if (pixels) {
                heap_caps_free(pixels);
                pixels = nullptr;
            }
        }
        if (!ok && !coverUrl.empty() && board_wifi_connected()) {
            if (yotoDownloadCover(coverUrl, &pixels, DETAIL_COVER_SIZE)) {
                sdcache::saveDetailCover(cardId, pixels, DETAIL_COVER_BYTES);
                ok = true;
            }
        }

        xSemaphoreTake(s_mboxMtx, portMAX_DELAY);
        if (s_detailCoverPixels) {
            heap_caps_free(s_detailCoverPixels);
            s_detailCoverPixels = nullptr;
        }
        s_detailCoverId = cardId;
        s_detailCoverPixels = ok ? pixels : nullptr;
        s_detailCoverOk = ok;
        s_detailCoverReady = true;
        xSemaphoreGive(s_mboxMtx);
        if (!ok && pixels) heap_caps_free(pixels);
        break;
    }
    case NET_DUMP_CONTENT:
    case NET_DUMP_LIBRARY: {
        std::string raw;
        bool ok = board_wifi_connected() &&
                  (req.cmd == NET_DUMP_LIBRARY ? yotoFetchRawLibraryJson(raw)
                                               : yotoFetchRawContentJson(req.strArg, raw));
        xSemaphoreTake(s_mboxMtx, portMAX_DELAY);
        s_dumpJson = ok ? std::move(raw) : std::string();
        s_dumpOk = ok;
        s_dumpDoneSeq = req.intArg;
        xSemaphoreGive(s_mboxMtx);
        break;
    }
    case NET_SIGN_OUT:
        httpCloseKeepAlive();
        yotoClearTokens();
        if (board_wifi_connected()) {
            while (!yotoAuthReady()) {
                if (!runDeviceFlow()) vTaskDelay(pdMS_TO_TICKS(5000));
            }
            syncDevicesAndState();
            syncLibraryNow();
        }
        break;
    case NET_OTA_CHECK: {
        std::string checkUrl;
        bool allowPre = false;
        xSemaphoreTake(s_mboxMtx, portMAX_DELAY);
        checkUrl = s_otaCheckUrl;
        allowPre = s_otaCheckAllowPrerelease;
        xSemaphoreGive(s_mboxMtx);
        if (checkUrl.empty()) {
            checkUrl = YOTO_OTA_MANIFEST_URL;
        }

        NetOtaStatus st;
        st.currentVersion = YOTO_TOUCH_VERSION;
        if (!board_wifi_connected()) {
            st.state = OtaState::Error;
            st.message = "Wi-Fi is offline";
            xSemaphoreTake(s_mboxMtx, portMAX_DELAY);
            s_otaStatus = st;
            s_otaStatusReady = true;
            xSemaphoreGive(s_mboxMtx);
            break;
        }
        st.state = OtaState::Checking;
        st.message = "Checking for updates...";
        xSemaphoreTake(s_mboxMtx, portMAX_DELAY);
        s_otaStatus = st;
        s_otaStatusReady = true;
        xSemaphoreGive(s_mboxMtx);

        OtaCheckResult res = otaCheckForUpdate(checkUrl, allowPre);
        st = NetOtaStatus{};
        st.currentVersion = res.currentVersion;
        st.latestVersion = res.latestVersion;
        st.firmwareUrl = res.firmwareUrl;
        st.expectedSha256 = res.expectedSha256;
        if (!res.ok) {
            st.state = OtaState::Error;
            st.message = res.error.empty() ? "Update check failed" : res.error;
        } else if (res.updateAvailable) {
            st.state = OtaState::Available;
            st.message = "Update available: v" + res.latestVersion;
        } else {
            st.state = OtaState::UpToDate;
            st.message = "You are up to date (v" + res.currentVersion + ")";
        }
        xSemaphoreTake(s_mboxMtx, portMAX_DELAY);
        s_otaStatus = st;
        s_otaStatusReady = true;
        xSemaphoreGive(s_mboxMtx);
        break;
    }
    case NET_OTA_INSTALL: {
        std::string url, targetVer, expectedSha, checkUrl;
        bool allowPre = false;
        xSemaphoreTake(s_mboxMtx, portMAX_DELAY);
        url = s_otaPendingUrl;
        targetVer = s_otaPendingVersion;
        expectedSha = s_otaPendingSha256;
        checkUrl = s_otaCheckUrl;
        allowPre = s_otaCheckAllowPrerelease;
        xSemaphoreGive(s_mboxMtx);
        if (checkUrl.empty()) checkUrl = YOTO_OTA_MANIFEST_URL;

        auto postOta = [&](const NetOtaStatus &st) {
            xSemaphoreTake(s_mboxMtx, portMAX_DELAY);
            s_otaStatus = st;
            s_otaStatusReady = true;
            xSemaphoreGive(s_mboxMtx);
        };

        NetOtaStatus st;
        st.currentVersion = YOTO_TOUCH_VERSION;
        st.latestVersion = targetVer;
        st.firmwareUrl = url;
        st.expectedSha256 = expectedSha;

        if (!board_wifi_connected()) {
            st.state = OtaState::Error;
            st.message = "Wi-Fi is offline";
            postOta(st);
            break;
        }

        if (url.empty()) {
            st.state = OtaState::Checking;
            st.message = "Checking for updates...";
            postOta(st);

            OtaCheckResult res = otaCheckForUpdate(checkUrl, allowPre);
            st = NetOtaStatus{};
            st.currentVersion = res.currentVersion;
            st.latestVersion = res.latestVersion;
            st.firmwareUrl = res.firmwareUrl;
            st.expectedSha256 = res.expectedSha256;
            if (!res.ok) {
                st.state = OtaState::Error;
                st.message = res.error.empty() ? "Update check failed" : res.error;
                postOta(st);
                break;
            }
            if (!res.updateAvailable) {
                st.state = OtaState::UpToDate;
                st.message = "You are up to date (v" + res.currentVersion + ")";
                postOta(st);
                break;
            }
            url = res.firmwareUrl;
            targetVer = res.latestVersion;
            expectedSha = res.expectedSha256;
        }

        s_otaInProgress.store(true);
        s_wantedPage.store(-1);
        s_wantedFillIdx.store(-1);
        xSemaphoreTake(s_mboxMtx, portMAX_DELAY);
        s_wantedCoverIds.clear();
        s_coversDone = false;
        xSemaphoreGive(s_mboxMtx);
        s_wantedCoversGen.fetch_add(1);

        st = NetOtaStatus{};
        st.currentVersion = YOTO_TOUCH_VERSION;
        st.latestVersion = targetVer;
        st.firmwareUrl = url;
        st.expectedSha256 = expectedSha;
        st.state = OtaState::Downloading;
        st.percent = 0;
        st.message = "Downloading v" + (targetVer.empty() ? std::string("update") : targetVer) + "...";
        postOta(st);

        std::string err;
        bool ok = otaPerformUpdate(url, [&](int pct, uint32_t dl, uint32_t tot) {
            NetOtaStatus pst;
            pst.currentVersion = YOTO_TOUCH_VERSION;
            pst.latestVersion = targetVer;
            pst.firmwareUrl = url;
            pst.expectedSha256 = expectedSha;
            pst.downloadedBytes = dl;
            pst.totalBytes = tot;
            pst.percent = pct;
            if (pct >= 100) {
                pst.state = OtaState::Verifying;
                pst.message = "Verifying firmware...";
            } else {
                pst.state = OtaState::Downloading;
                if (pct >= 0) {
                    pst.message = "Downloading... " + std::to_string(pct) + "%";
                } else {
                    pst.message = "Downloading... " + std::to_string(dl / 1024u) + " KB";
                }
            }
            postOta(pst);
        }, err, expectedSha);

        if (ok) {
            NetOtaStatus rst;
            rst.currentVersion = YOTO_TOUCH_VERSION;
            rst.latestVersion = targetVer;
            rst.firmwareUrl = url;
            rst.expectedSha256 = expectedSha;
            rst.state = OtaState::Rebooting;
            rst.percent = 100;
            rst.message = "Update installed! Rebooting...";
            postOta(rst);
            vTaskDelay(pdMS_TO_TICKS(1200));
            esp_restart();
            // Host tests return from esp_restart(); clear flag so subsequent ops work.
            s_otaInProgress.store(false);
        } else {
            s_otaInProgress.store(false);
            NetOtaStatus est;
            est.currentVersion = YOTO_TOUCH_VERSION;
            est.latestVersion = targetVer;
            est.firmwareUrl = url;
            est.expectedSha256 = expectedSha;
            est.state = OtaState::Error;
            est.message = err.empty() ? "Update failed" : err;
            postOta(est);
        }
        break;
    }
    }
}

static void netTask(void *) {
    s_netTaskAlive.store(true);
    if (!device_config_is_ready()) {
        s_needsSetup.store(true);
        postStatus("Setup required");
        ESP_LOGW(TAG, "device not provisioned; waiting for USB serial setup");
        while (!device_config_is_ready()) {
            vTaskDelay(pdMS_TO_TICKS(500));
        }
        s_needsSetup.store(false);
    }

    postStatus("Connecting WiFi...");
    std::string ssid = device_config_wifi_ssid();
    std::string pass = device_config_wifi_password();
    esp_err_t err = board_wifi_connect(ssid.c_str(), pass.c_str(), 20000);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "initial WiFi timeout (%s) — continuing in offline mode", esp_err_to_name(err));
        postStatus("Offline cache (WiFi retrying)");
    }

    bool syncedOnBoot = false;

    auto performInitialOnlineSync = [&]() {
        board_sntp_start();
        for (int i = 0; i < 50 && time(nullptr) < 1700000000; i++) {
            vTaskDelay(pdMS_TO_TICKS(100));
        }
        while (!yotoAuthReady() && board_wifi_connected()) {
            postStatus("Pairing required...");
            if (!runDeviceFlow()) vTaskDelay(pdMS_TO_TICKS(5000));
        }
        if (yotoAuthReady() && board_wifi_connected()) {
            syncDevicesAndState();
            syncLibraryNow();
            syncedOnBoot = true;
        }
    };

    if (board_wifi_connected()) {
        performInitialOnlineSync();
    }

    NetRequest req;
    for (;;) {
        if ((!syncedOnBoot || yotoAuthRevoked()) && board_wifi_connected()) {
            performInitialOnlineSync();
            continue;
        }

        // 1. Drain high-priority interactive/metadata queue before bulk cover work.
        if (xQueueReceive(s_ctrlQueue, &req, 0) == pdTRUE) {
            handleCommand(req);
            continue;
        }

        // 2. Process latest coalesced card-ID cover fetch (Series/Authors/Home) first.
        if (!s_otaInProgress.load()) {
            if (s_wantedCoversGen.load() != s_handledCoversGen) {
                fetchRequestedCovers();
                continue;
            }

            int page = s_wantedPage.load();
            if (page >= 0) {
                fetchPageCovers(page);
                continue;
            }

            // 3. Process single background SD cache fill item.
            int fillIdx = s_wantedFillIdx.exchange(-1);
            if (fillIdx >= 0) {
                bool saved = fillOneCover(fillIdx);
                xSemaphoreTake(s_mboxMtx, portMAX_DELAY);
                s_cacheFillIndex = fillIdx;
                s_cacheFillSaved = saved;
                s_cacheFillReady = true;
                xSemaphoreGive(s_mboxMtx);
                continue;
            }

            // 4. Warm one missing cover per tick on Core 0 in visible-page order.
            if (syncedOnBoot && board_wifi_connected() && sdcache::ready() && !s_bgFillDone.load()) {
                warmOneVisibleCoverOnCore0();
                continue;
            }
        }

        if (xQueueReceive(s_ctrlQueue, &req, pdMS_TO_TICKS(500)) == pdTRUE) {
            handleCommand(req);
        }
    }
}

static void sendReq(NetCmd cmd, int intArg = 0, const char *strArg = nullptr,
                    const char *strArg2 = nullptr) {
    if (!s_ctrlQueue) return;
    NetRequest r = {};
    r.cmd = cmd;
    r.intArg = intArg;
    if (strArg) strlcpy(r.strArg, strArg, sizeof(r.strArg));
    if (strArg2) strlcpy(r.strArg2, strArg2, sizeof(r.strArg2));
    xQueueSend(s_ctrlQueue, &r, 0);
}

static void wakeWorker() {
    if (s_ctrlQueue && uxQueueMessagesWaiting(s_ctrlQueue) == 0) {
        sendReq(NET_WAKE);
    }
}

void net_task_start() {
    if (!s_mboxMtx) s_mboxMtx = xSemaphoreCreateMutex();
    if (!s_ctrlQueue) s_ctrlQueue = xQueueCreate(16, sizeof(NetRequest));
    s_wantedPage.store(-1);
    s_wantedFillIdx.store(-1);
    xTaskCreatePinnedToCore(netTask, "net", 16384, nullptr, 5, &s_taskHandle, 0);
}

bool net_task_is_alive() {
    return s_netTaskAlive.load();
}

uint32_t net_task_stack_hwm() {
    return s_taskHandle ? (uint32_t)uxTaskGetStackHighWaterMark(s_taskHandle) : 0;
}

void net_play_card(const std::string &cardId, const std::string &chapterKey) {
    sendReq(NET_PLAY, 0, cardId.c_str(), chapterKey.empty() ? nullptr : chapterKey.c_str());
}
void net_pause()                                       { sendReq(NET_PAUSE); }
void net_resume()                                      { sendReq(NET_RESUME); }
void net_stop()                                        { sendReq(NET_STOP); }
void net_set_volume(int vol)                           { sendReq(NET_VOLUME, vol); }
void net_set_device(const std::string &deviceId, const std::string &name) {
    sendReq(NET_SET_DEVICE, 0, deviceId.c_str(), name.c_str());
}
void net_fetch_devices()                               { sendReq(NET_FETCH_DEVICES); }
void net_fetch_device_state()                          { sendReq(NET_FETCH_DEVICE_STATE); }
void net_fetch_manifest()                              { sendReq(NET_FETCH_MANIFEST); }
void net_fetch_page(int page) {
    s_wantedPage.store(page);
    if (s_bgFillLastPage.exchange(page) != page) {
        s_bgFillGeneration.fetch_add(1);
        s_bgFillDone.store(false);
    }
    wakeWorker();
}
void net_fetch_covers(const std::vector<std::string> &cardIds) {
    if (!s_mboxMtx) s_mboxMtx = xSemaphoreCreateMutex();
    std::vector<std::string> filtered;
    filtered.reserve(cardIds.size());
    std::unordered_set<std::string> seen;
    seen.reserve(cardIds.size() * 2 + 1);
    for (const std::string &id : cardIds) {
        if (id.empty() || !seen.insert(id).second) continue;
        if (cover_cache_has(id) || cover_cache_is_no_cover(id)) continue;
        filtered.push_back(id);
    }

    bool empty = filtered.empty();
    xSemaphoreTake(s_mboxMtx, portMAX_DELAY);
    if (empty && s_wantedCoverIds.empty()) {
        xSemaphoreGive(s_mboxMtx);
        return;
    }
    s_wantedCoverIds = std::move(filtered);
    s_coversDone = false;
    xSemaphoreGive(s_mboxMtx);
    s_wantedCoversGen.fetch_add(1);
    if (!empty) {
        wakeWorker();
    }
}
void net_fetch_detail(const std::string &cardId)       { sendReq(NET_FETCH_DETAIL, 0, cardId.c_str()); }
void net_fetch_detail_cover(const std::string &cardId) { sendReq(NET_FETCH_DETAIL_COVER, 0, cardId.c_str()); }
void net_fill_cover(int libraryIndex) {
    s_wantedFillIdx.store(libraryIndex);
    wakeWorker();
}
void net_sign_out()                                    { sendReq(NET_SIGN_OUT); }

void net_ota_check(const std::string &manifestUrl, bool allowPrerelease) {
    if (!s_mboxMtx) s_mboxMtx = xSemaphoreCreateMutex();
    xSemaphoreTake(s_mboxMtx, portMAX_DELAY);
    s_otaCheckUrl = manifestUrl;
    s_otaCheckAllowPrerelease = allowPrerelease;
    xSemaphoreGive(s_mboxMtx);
    sendReq(NET_OTA_CHECK);
}

void net_ota_install(const std::string &firmwareUrl, const std::string &targetVersion,
                     const std::string &expectedSha256) {
    if (!s_mboxMtx) s_mboxMtx = xSemaphoreCreateMutex();
    xSemaphoreTake(s_mboxMtx, portMAX_DELAY);
    s_otaPendingUrl = firmwareUrl;
    s_otaPendingVersion = targetVersion;
    s_otaPendingSha256 = expectedSha256;
    xSemaphoreGive(s_mboxMtx);
    sendReq(NET_OTA_INSTALL);
}

bool net_ota_in_progress() {
    return s_otaInProgress.load();
}

static bool waitForDump(int seq, std::string &outJson, uint32_t timeoutMs) {
    uint32_t waited = 0;
    while (waited < timeoutMs) {
        xSemaphoreTake(s_mboxMtx, portMAX_DELAY);
        bool done = (s_dumpDoneSeq == seq);
        bool ok = false;
        if (done) {
            ok = s_dumpOk;
            if (ok) outJson = std::move(s_dumpJson);
            s_dumpJson.clear();
        }
        xSemaphoreGive(s_mboxMtx);
        if (done) return ok;
        vTaskDelay(pdMS_TO_TICKS(25));
        waited += 25;
    }
    return false;
}

bool net_fetch_raw_content(const std::string &cardId, std::string &outJson, uint32_t timeoutMs) {
    outJson.clear();
    if (!s_ctrlQueue || !s_mboxMtx || cardId.empty() || !board_wifi_connected()) return false;
    int seq = s_dumpSeq.fetch_add(1) + 1;
    sendReq(NET_DUMP_CONTENT, seq, cardId.c_str());
    return waitForDump(seq, outJson, timeoutMs);
}

bool net_fetch_raw_library(std::string &outJson, uint32_t timeoutMs) {
    outJson.clear();
    if (!s_ctrlQueue || !s_mboxMtx || !board_wifi_connected()) return false;
    int seq = s_dumpSeq.fetch_add(1) + 1;
    sendReq(NET_DUMP_LIBRARY, seq);
    return waitForDump(seq, outJson, timeoutMs);
}

bool net_needs_setup() {
    return s_needsSetup.load();
}

bool net_pop_status(std::string &outStatus) {
    if (!s_mboxMtx) return false;
    xSemaphoreTake(s_mboxMtx, portMAX_DELAY);
    bool dirty = s_statusDirty;
    if (dirty) {
        outStatus = s_statusText;
        s_statusDirty = false;
    }
    xSemaphoreGive(s_mboxMtx);
    return dirty;
}

bool net_get_auth_prompt(bool &outActive, std::string &outUserCode, std::string &outUri) {
    if (!s_mboxMtx) return false;
    xSemaphoreTake(s_mboxMtx, portMAX_DELAY);
    outActive = s_authActive;
    if (s_authActive) {
        outUserCode = s_authCode;
        outUri = s_authUri;
    }
    xSemaphoreGive(s_mboxMtx);
    return outActive;
}

bool net_pop_manifest(bool &outOk, std::vector<CardMeta> &outCards) {
    if (!s_mboxMtx) return false;
    xSemaphoreTake(s_mboxMtx, portMAX_DELAY);
    bool ready = s_manifestReady;
    if (ready) {
        outOk = s_manifestOk;
        outCards = std::move(s_manifestCards);
        s_manifestCards.clear();
        s_manifestReady = false;
    }
    xSemaphoreGive(s_mboxMtx);
    return ready;
}

bool net_pop_invalidated_covers(std::vector<std::string> &outIds) {
    outIds.clear();
    if (!s_mboxMtx) return false;
    xSemaphoreTake(s_mboxMtx, portMAX_DELAY);
    if (s_invalidatedCovers.empty()) {
        xSemaphoreGive(s_mboxMtx);
        return false;
    }
    outIds = std::move(s_invalidatedCovers);
    s_invalidatedCovers.clear();
    xSemaphoreGive(s_mboxMtx);
    return true;
}

bool net_pop_page_ready(int &outPage) {
    if (!s_mboxMtx) return false;
    xSemaphoreTake(s_mboxMtx, portMAX_DELAY);
    bool ready = s_pageReady;
    if (ready) {
        outPage = s_pageNum;
        s_pageReady = false;
    }
    xSemaphoreGive(s_mboxMtx);
    return ready;
}

bool net_pop_covers_ready(bool &outDone) {
    if (!s_mboxMtx) return false;
    xSemaphoreTake(s_mboxMtx, portMAX_DELAY);
    bool ready = s_coversReady;
    if (ready) {
        outDone = s_coversDone;
        s_coversReady = false;
        s_coversDone = false;
    }
    xSemaphoreGive(s_mboxMtx);
    return ready;
}

bool net_pop_detail(std::string &outCardId, YotoCardDetail &outDetail) {
    if (!s_mboxMtx) return false;
    xSemaphoreTake(s_mboxMtx, portMAX_DELAY);
    bool ready = s_detailReady;
    if (ready) {
        outCardId = std::move(s_detailId);
        outDetail = std::move(s_detailResult);
        s_detailReady = false;
    }
    xSemaphoreGive(s_mboxMtx);
    return ready;
}

bool net_pop_detail_cover(std::string &outCardId, uint8_t *&outRgb565, bool &outOk) {
    if (!s_mboxMtx) return false;
    xSemaphoreTake(s_mboxMtx, portMAX_DELAY);
    bool ready = s_detailCoverReady;
    if (ready) {
        outCardId = std::move(s_detailCoverId);
        outRgb565 = s_detailCoverPixels;
        outOk = s_detailCoverOk;
        s_detailCoverPixels = nullptr;
        s_detailCoverOk = false;
        s_detailCoverReady = false;
    }
    xSemaphoreGive(s_mboxMtx);
    return ready;
}

bool net_pop_devices(bool &outOk, std::vector<YotoDevice> &outDevices) {
    if (!s_mboxMtx) return false;
    xSemaphoreTake(s_mboxMtx, portMAX_DELAY);
    bool ready = s_devicesReady;
    if (ready) {
        outOk = s_devicesOk;
        outDevices = std::move(s_devices);
        s_devices.clear();
        s_devicesReady = false;
    }
    xSemaphoreGive(s_mboxMtx);
    return ready;
}

bool net_pop_device_state(bool &outOk, YotoDeviceState &outState) {
    if (!s_mboxMtx) return false;
    xSemaphoreTake(s_mboxMtx, portMAX_DELAY);
    bool ready = s_devStateReady;
    if (ready) {
        outOk = s_devStateOk;
        outState = s_devState;
        s_devStateReady = false;
    }
    xSemaphoreGive(s_mboxMtx);
    return ready;
}

bool net_pop_cache_fill(int &outIndex, bool &outSaved) {
    if (!s_mboxMtx) return false;
    xSemaphoreTake(s_mboxMtx, portMAX_DELAY);
    bool ready = s_cacheFillReady;
    if (ready) {
        outIndex = s_cacheFillIndex;
        outSaved = s_cacheFillSaved;
        s_cacheFillReady = false;
    }
    xSemaphoreGive(s_mboxMtx);
    return ready;
}

bool net_pop_toast(NetToast &outToast) {
    if (!s_mboxMtx) return false;
    xSemaphoreTake(s_mboxMtx, portMAX_DELAY);
    bool ready = s_toastReady;
    if (ready) {
        outToast = std::move(s_toast);
        s_toast.message.clear();
        s_toastReady = false;
    }
    xSemaphoreGive(s_mboxMtx);
    return ready;
}

bool net_pop_ota_status(NetOtaStatus &outStatus) {
    if (!s_mboxMtx) return false;
    xSemaphoreTake(s_mboxMtx, portMAX_DELAY);
    bool ready = s_otaStatusReady;
    if (ready) {
        outStatus = s_otaStatus;
        s_otaStatusReady = false;
    }
    xSemaphoreGive(s_mboxMtx);
    return ready;
}

NetOtaStatus net_get_ota_status() {
    if (!s_mboxMtx) return NetOtaStatus{};
    xSemaphoreTake(s_mboxMtx, portMAX_DELAY);
    NetOtaStatus copy = s_otaStatus;
    xSemaphoreGive(s_mboxMtx);
    return copy;
}
