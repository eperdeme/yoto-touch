// test_yoto_api.cpp — Unit tests for OAuth device flow, rotating refresh token
// safety, library/detail parsing, multi-device switching, volume clamping,
// and PNG cover decode + letterboxing.
#include "test_harness.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unistd.h>

#include "app/device_config.h"
#include "esp_heap_caps.h"
#include "fixtures.h"
#include "host_board.h"
#include "host_http.h"
#include "host_runtime.h"
#include "net/yoto_api.h"
#include "storage/sd_cache.h"

static std::string makeTempSd(const char *tag) {
    char dir[96];
    snprintf(dir, sizeof(dir), "/tmp/yoto_test_%s_%d", tag, (int)getpid());
    std::string cmd = std::string("rm -rf ") + dir + " && mkdir -p " + dir;
    if (system(cmd.c_str()) != 0) abort();
    return dir;
}

static void resetEnv(const std::string &sdDir) {
    host_runtime_reset();
    host_set_fast_delays(true);
    host_http_reset();
    host_sd_set_root(sdDir);
    host_sd_set_mounted(true);
    sdcache::begin();
    device_config_init();
    yotoApiInit();
}

static bool test_device_code_flow_and_nvs_persistence() {
    std::string sd = makeTempSd("api1");
    resetEnv(sd);

    int pollCount = 0;
    host_http_set_handler([&](const HttpCall &c) -> HttpResponse {
        HttpResponse r;
        if (c.url.find("/oauth/device/code") != std::string::npos) {
            r.status = 200;
            r.body = "{\"device_code\":\"dc-9\",\"user_code\":\"WXYZ-5678\","
                     "\"verification_uri\":\"https://yoto.io/link\",\"interval\":1,\"expires_in\":300}";
            return r;
        }
        if (c.url.find("/oauth/token") != std::string::npos) {
            pollCount++;
            if (pollCount == 1) {
                r.status = 403;
                r.body = "{\"error\":\"authorization_pending\"}";
            } else {
                r.status = 200;
                r.body = "{\"access_token\":\"acc-new\",\"refresh_token\":\"ref-new\",\"expires_in\":3600}";
            }
            return r;
        }
        r.status = 404;
        return r;
    });

    TEST_ASSERT(!yotoAuthReady());
    DeviceCodeResult dc = yotoStartDeviceFlow();
    TEST_ASSERT(dc.ok);
    TEST_ASSERT_STR_EQ(dc.userCode, "WXYZ-5678");
    TEST_ASSERT_STR_EQ(dc.deviceCode, "dc-9");

    TEST_ASSERT_STR_EQ(yotoPollDeviceFlow(dc.deviceCode), "pending");
    TEST_ASSERT(!yotoAuthReady());
    TEST_ASSERT_STR_EQ(yotoPollDeviceFlow(dc.deviceCode), "authorized");
    TEST_ASSERT(yotoAuthReady());
    TEST_ASSERT_STR_EQ(yotoGetAccessToken(), "acc-new");

    // Re-init from NVS and confirm tokens survived.
    yotoApiInit();
    TEST_ASSERT(yotoAuthReady());
    TEST_ASSERT_STR_EQ(yotoGetAccessToken(), "acc-new");
    return true;
}

static bool test_refresh_token_rotation_and_transient_safety() {
    std::string sd = makeTempSd("api2");
    resetEnv(sd);

    host_nvs_set_str("yoto_auth", "refresh", "ref-keep");
    host_nvs_set_str("yoto_auth", "access", "");
    yotoApiInit();

    // Case 1: transient network errors (-1) and 500s must NOT clear refresh token.
    int attempts = 0;
    host_http_set_handler([&](const HttpCall &c) -> HttpResponse {
        HttpResponse r;
        if (c.url.find("/oauth/token") != std::string::npos) {
            attempts++;
            r.status = (attempts == 1) ? -1 : 500;
            return r;
        }
        r.status = 404;
        return r;
    });

    TEST_ASSERT(!yotoEnsureToken());
    TEST_ASSERT_EQ(attempts, 3);
    TEST_ASSERT(yotoAuthReady());
    TEST_ASSERT_STR_EQ(host_nvs_get_str("yoto_auth", "refresh"), "ref-keep");

    // Case 2: 200 rotates refresh token; then 401 on API triggers one refresh + retry.
    int libCalls = 0;
    host_http_set_handler([&](const HttpCall &c) -> HttpResponse {
        HttpResponse r;
        if (c.url.find("/oauth/token") != std::string::npos) {
            r.status = 200;
            r.body = "{\"access_token\":\"acc-rot\",\"refresh_token\":\"ref-rot\",\"expires_in\":3600}";
            return r;
        }
        if (c.url.find("/card/family/library") != std::string::npos) {
            libCalls++;
            if (libCalls == 1) {
                r.status = 401;
                return r;
            }
            r.status = 200;
            r.body = fixtures::sampleLibraryJson().c_str();
            return r;
        }
        r.status = 404;
        return r;
    });

    TEST_ASSERT(yotoEnsureToken());
    TEST_ASSERT_STR_EQ(host_nvs_get_str("yoto_auth", "refresh"), "ref-rot");

    YotoCardList cards;
    TEST_ASSERT(yotoFetchLibrary(cards));
    TEST_ASSERT_EQ(libCalls, 2);
    TEST_ASSERT_EQ(cards.size(), 22u);

    // Case 3: explicit invalid_grant clears stored auth and flags yotoAuthRevoked().
    host_http_set_handler([&](const HttpCall &) -> HttpResponse {
        return {400, "{\"error\":\"invalid_grant\"}"};
    });
    host_nvs_set_str("yoto_auth", "access", "");
    yotoApiInit();
    TEST_ASSERT(!yotoAuthRevoked());
    TEST_ASSERT(!yotoEnsureToken());
    TEST_ASSERT(!yotoAuthReady());
    TEST_ASSERT(yotoAuthRevoked());
    return true;
}

static bool test_optional_device_state_403_never_rotates_token() {
    std::string sd = makeTempSd("api3");
    resetEnv(sd);

    host_nvs_set_str("yoto_auth", "refresh", "ref-1");
    host_nvs_set_str("yoto_auth", "access", "acc-1");
    host_nvs_set_str("yoto_auth", "device", "dev-bedroom");
    yotoApiInit();

    host_http_set_handler([](const HttpCall &c) -> HttpResponse {
        if (c.url.find("/config") != std::string::npos ||
            c.url.find("/status") != std::string::npos) {
            return {403, "{\"error\":\"forbidden\"}"};
        }
        if (c.url.find("/oauth/token") != std::string::npos) {
            return {200, "{\"access_token\":\"acc-2\",\"refresh_token\":\"ref-2\",\"expires_in\":3600}"};
        }
        return {404, ""};
    });

    host_http_clear_calls();
    YotoDeviceState st;
    TEST_ASSERT(!yotoFetchDeviceState(st));

    for (const auto &call : host_http_calls()) {
        TEST_ASSERT(call.url.find("/oauth/token") == std::string::npos);
    }
    // Second call skips disabled optional endpoints cleanly.
    host_http_clear_calls();
    TEST_ASSERT(!yotoFetchDeviceState(st));
    TEST_ASSERT_EQ(host_http_calls().size(), 0u);
    return true;
}

static bool test_library_parse_series_podcast_and_fallback() {
    std::string sd = makeTempSd("api4");
    resetEnv(sd);
    fixtures::installDefaultHttpMocks();
    host_nvs_set_str("yoto_auth", "refresh", "ref-1");
    host_nvs_set_str("yoto_auth", "access", "acc-1");
    yotoApiInit();

    YotoCardList cards;
    TEST_ASSERT(yotoFetchLibrary(cards));
    TEST_ASSERT_EQ(cards.size(), 22u);

    TEST_ASSERT_STR_EQ(cards[0].cardId, "card-01");
    TEST_ASSERT_STR_EQ(cards[0].series, "Gruffalo Tales");
    TEST_ASSERT_EQ(cards[0].sequenceNumber, 1);
    TEST_ASSERT_STR_EQ(cards[6].playbackType, "podcast");
    TEST_ASSERT_STR_EQ(cards[8].shareType, "myo");

    // Detail sidecar was cached on SD; offline yotoFetchCardDetail reads it!
    std::string sidecar;
    TEST_ASSERT(sdcache::loadDetailJson("card-01", sidecar));
    host_http_set_handler([](const HttpCall &) -> HttpResponse { return {-1, ""}; });
    YotoCardDetail det;
    TEST_ASSERT(yotoFetchCardDetail("card-01", det));
    TEST_ASSERT(det.description.find("Gruffalo") != std::string::npos);
    TEST_ASSERT(det.description.find("\xe2\x80\x94") == std::string::npos);  // em-dash sanitized to '-'
    TEST_ASSERT(det.chapters.size() == 3u);
    TEST_ASSERT_STR_EQ(det.chapters[0].key, "01");
    TEST_ASSERT_STR_EQ(det.series, "Gruffalo Tales");

    // Non-series hashtag in note ("Great #bedtime card") must NOT create a bogus series.
    host_http_set_handler([](const HttpCall &c) -> HttpResponse {
        if (c.url.find("/card/family/library") != std::string::npos) {
            return {200, "{\"cards\":[{\"cardId\":\"hash-1\",\"title\":\"Curly \xe2\x80\x99Title\xe2\x80\x9d\","
                         "\"metadata\":{\"note\":\"Great #bedtime card\"}}]}"};
        }
        return {404, ""};
    });
    YotoCardList hcards;
    TEST_ASSERT(yotoFetchLibrary(hcards));
    TEST_ASSERT_EQ(hcards.size(), 1u);
    TEST_ASSERT_STR_EQ(hcards[0].series, "");
    TEST_ASSERT_STR_EQ(hcards[0].title, "Curly 'Title\"");

    // Fallback to /content/mine when /card/family/library fails.
    host_http_set_handler([](const HttpCall &c) -> HttpResponse {
        if (c.url.find("/card/family/library") != std::string::npos) return {500, ""};
        if (c.url.find("/content/mine") != std::string::npos) {
            return {200, "{\"cards\":[{\"cardId\":\"myo-99\",\"title\":\"Fallback Story\",\"shareType\":\"myo\"}]}"};
        }
        return {404, ""};
    });
    YotoCardList fb;
    TEST_ASSERT(yotoFetchLibrary(fb));
    TEST_ASSERT_EQ(fb.size(), 1u);
    TEST_ASSERT_STR_EQ(fb[0].cardId, "myo-99");
    return true;
}

static bool test_multi_device_and_volume_clamping() {
    std::string sd = makeTempSd("api5");
    resetEnv(sd);
    fixtures::installDefaultHttpMocks();
    host_nvs_set_str("yoto_auth", "refresh", "ref-1");
    host_nvs_set_str("yoto_auth", "access", "acc-1");
    yotoApiInit();

    std::vector<YotoDevice> devs;
    TEST_ASSERT(yotoListDevices(devs));
    TEST_ASSERT_EQ(devs.size(), 2u);
    TEST_ASSERT_STR_EQ(yotoGetDeviceId(), "dev-bedroom");
    TEST_ASSERT_STR_EQ(yotoGetDeviceName(), "Bedroom Yoto");

    yotoSetDevice("dev-living", "Living Room Mini");
    yotoApiInit();
    TEST_ASSERT_STR_EQ(yotoGetDeviceId(), "dev-living");
    TEST_ASSERT_STR_EQ(yotoGetDeviceName(), "Living Room Mini");

    host_http_clear_calls();
    TEST_ASSERT(yotoSetVolume(95));  // config fixture has maxVolumeLimit=70
    bool sawClamped = false;
    for (const auto &c : host_http_calls()) {
        if (c.url.find("/command/volume/set") != std::string::npos) {
            sawClamped = (c.body == "{\"volume\":70}");
        }
    }
    TEST_ASSERT(sawClamped);

    // Chapter playback includes chapterKey in payload.
    host_http_clear_calls();
    TEST_ASSERT(yotoPlayCard("card-01", "02"));
    bool sawChapter = false;
    for (const auto &c : host_http_calls()) {
        if (c.url.find("/command/card/start") != std::string::npos &&
            c.body.find("\"chapterKey\":\"02\"") != std::string::npos) {
            sawChapter = true;
        }
    }
    TEST_ASSERT(sawChapter);
    return true;
}

static bool test_cover_png_decode_and_letterbox() {
    std::string sd = makeTempSd("api6");
    resetEnv(sd);

    // Tall portrait PNG (80x160) -> should letterbox into 160x160 with dark 0x1926 bars
    // at x=0..39 and x=120..159.
    host_http_set_download_handler([](const std::string &url, const HttpHeaders &) -> MockBinResponse {
        if (url.find("portrait") != std::string::npos) {
            return {200, fixtures::makeCardPng(80, 160, 220, 40, 40, 200, 20, 20, 255)};
        }
        return {200, fixtures::makeCardPng(320, 320, 40, 180, 90, 20, 120, 60, 255)};
    });

    uint8_t *rgb = nullptr;
    TEST_ASSERT(yotoDownloadCover("https://cdn.yotoplay.com/portrait.png", &rgb, 160));
    TEST_ASSERT(rgb != nullptr);
    TEST_ASSERT_EQ(((uintptr_t)rgb & 63u), 0u);  // 64-byte aligned

    // Top-left pixel (x=2, y=10) is inside left letterbox bar -> RGB565 0x1926 (LE: 0x26, 0x19)
    size_t barOff = (10 * 160 + 2) * 2;
    uint16_t barPx = (uint16_t)rgb[barOff] | ((uint16_t)rgb[barOff + 1] << 8);
    TEST_ASSERT_EQ(barPx, 0x1926u);

    // Center pixel (x=80, y=80) is inside the white badge or red image -> not letterbox bar
    size_t midOff = (80 * 160 + 80) * 2;
    uint16_t midPx = (uint16_t)rgb[midOff] | ((uint16_t)rgb[midOff + 1] << 8);
    TEST_ASSERT(midPx != 0x1926u);
    heap_caps_free(rgb);

    // 320x320 detail cover
    uint8_t *detRgb = nullptr;
    TEST_ASSERT(yotoDownloadCover("https://cdn.yotoplay.com/square.png", &detRgb, 320));
    TEST_ASSERT(detRgb != nullptr);
    TEST_ASSERT_EQ(((uintptr_t)detRgb & 63u), 0u);
    heap_caps_free(detRgb);
    return true;
}

static bool test_summary_sidecar_enriches_from_content_endpoint() {
    std::string sd = makeTempSd("api7");
    resetEnv(sd);
    host_nvs_set_str("yoto_auth", "refresh", "ref-sum");
    host_nvs_set_str("yoto_auth", "access", "acc-sum");
    yotoApiInit();

    int contentCalls = 0;
    host_http_set_handler([&](const HttpCall &c) -> HttpResponse {
        if (c.url.find("/card/family/library") != std::string::npos) {
            return {200, "{\"cards\":[{\"cardId\":\"sum-1\",\"title\":\"Summary Book\","
                         "\"metadata\":{\"author\":\"Jane Author\",\"media\":{\"duration\":600}}}]}"};
        }
        if (c.url.find("/content/sum-1") != std::string::npos) {
            contentCalls++;
            return {200, "{\"card\":{\"cardId\":\"sum-1\",\"title\":\"Summary Book\","
                         "\"metadata\":{\"author\":\"Jane Author\","
                         "\"description\":\"A full book blurb fetched from /content.\"},"
                         "\"content\":{\"chapters\":[{\"key\":\"01\",\"title\":\"Intro\","
                         "\"tracks\":[{\"duration\":120}]},{\"key\":\"02\",\"title\":\"Ch 2\","
                         "\"tracks\":[{\"duration\":480}]}]}}}"};
        }
        return {404, ""};
    });

    YotoCardList cards;
    TEST_ASSERT(yotoFetchLibrary(cards));
    TEST_ASSERT_EQ(cards.size(), 1u);

    // Summary sidecar on SD lacks description and chapters -> must fetch /content/sum-1
    YotoCardDetail det;
    TEST_ASSERT(yotoFetchCardDetail("sum-1", det));
    TEST_ASSERT_EQ(contentCalls, 1);
    TEST_ASSERT_STR_EQ(det.description, "A full book blurb fetched from /content.");
    TEST_ASSERT_EQ(det.chapters.size(), 2u);
    TEST_ASSERT_STR_EQ(det.chapters[0].title, "Intro");

    // Switch offline -> enriched SD sidecar now satisfies detail without network!
    host_http_set_handler([](const HttpCall &) -> HttpResponse { return {-1, ""}; });
    YotoCardDetail det2;
    TEST_ASSERT(yotoFetchCardDetail("sum-1", det2));
    TEST_ASSERT_STR_EQ(det2.description, "A full book blurb fetched from /content.");
    TEST_ASSERT_EQ(det2.chapters.size(), 2u);
    return true;
}

static bool test_oauth_slow_down_and_urlencode_and_latin1() {
    std::string sd = makeTempSd("api8");
    resetEnv(sd);

    std::string lastPostBody;
    host_http_set_handler([&](const HttpCall &c) -> HttpResponse {
        if (c.url.find("/oauth/token") != std::string::npos) {
            lastPostBody = c.body;
            return {400, "{\"error\":\"slow_down\"}"};
        }
        if (c.url.find("/card/family/library") != std::string::npos) {
            return {200, "{\"cards\":[{\"cardId\":\"fr-1\","
                         "\"title\":\"Pok\\u00e9mon & Ast\\u00e9rix: Am\\u00e9lie Ni\\u00f1o \\u00dcber \\u0152uvre\"}]}"};
        }
        return {404, ""};
    });

    TEST_ASSERT_STR_EQ(yotoPollDeviceFlow("abc+def/ghi=1"), "slow_down");
    TEST_ASSERT(lastPostBody.find("device_code=abc%2Bdef%2Fghi%3D1") != std::string::npos);

    host_nvs_set_str("yoto_auth", "refresh", "ref-1");
    host_nvs_set_str("yoto_auth", "access", "acc-1");
    yotoApiInit();
    YotoCardList cards;
    TEST_ASSERT(yotoFetchLibrary(cards));
    TEST_ASSERT_EQ(cards.size(), 1u);
    TEST_ASSERT_STR_EQ(cards[0].title, "Pokemon & Asterix: Amelie Nino Uber OEuvre");

    // In-memory device switch does NOT write NVS; yotoSetDevice does.
    host_nvs_set_str("yoto_auth", "device", "dev-persisted");
    yotoApiInit();
    yotoSelectDeviceInMemory("dev-temp", "Temp Player");
    TEST_ASSERT_STR_EQ(yotoGetDeviceId(), "dev-temp");
    TEST_ASSERT_STR_EQ(host_nvs_get_str("yoto_auth", "device"), "dev-persisted");
    yotoSetDevice("dev-new", "New Player");
    TEST_ASSERT_STR_EQ(host_nvs_get_str("yoto_auth", "device"), "dev-new");
    return true;
}

static bool test_external_cover_url_and_jpeg_decode() {
    std::string sd = makeTempSd("api9");
    resetEnv(sd);

    // Minimal valid 8x8 grayscale baseline JPEG (SOI, DQT, SOF0, DHT, SOS, EOI).
    static const uint8_t kTinyJpeg[] = {
        0xFF, 0xD8, 0xFF, 0xDB, 0x00, 0x43, 0x00, 0x10, 0x10, 0x10, 0x10, 0x10,
        0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10,
        0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10,
        0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10,
        0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10,
        0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0xFF,
        0xC0, 0x00, 0x0B, 0x08, 0x00, 0x08, 0x00, 0x08, 0x01, 0x01, 0x11, 0x00,
        0xFF, 0xC4, 0x00, 0x26, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x01,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0xFF, 0xDA, 0x00, 0x08, 0x01, 0x01, 0x00, 0x00,
        0x3F, 0x00, 0x3F, 0xFF, 0xD9,
    };

    std::string seenUrl;
    host_http_set_download_handler([&](const std::string &url, const HttpHeaders &) -> MockBinResponse {
        seenUrl = url;
        std::vector<uint8_t> jpg(kTinyJpeg, kTinyJpeg + sizeof(kTinyJpeg));
        return {200, std::move(jpg)};
    });

    const std::string extUrl = "https://podcast.example.com/art.jpg?sig=abc";
    uint8_t *rgb = nullptr;
    TEST_ASSERT(yotoDownloadCover(extUrl, &rgb, 160));
    TEST_ASSERT(rgb != nullptr);
    TEST_ASSERT_EQ(((uintptr_t)rgb & 63u), 0u);
    // External host must NOT get ?width=&quality= appended.
    TEST_ASSERT_STR_EQ(seenUrl, extUrl);
    // Decoded JPEG center pixel should be non-letterbox gray (~0x8410).
    size_t midOff = (80 * 160 + 80) * 2;
    uint16_t midPx = (uint16_t)rgb[midOff] | ((uint16_t)rgb[midOff + 1] << 8);
    TEST_ASSERT(midPx != 0x1926u);
    heap_caps_free(rgb);
    return true;
}

int main() {
    RUN_TEST(test_device_code_flow_and_nvs_persistence);
    RUN_TEST(test_refresh_token_rotation_and_transient_safety);
    RUN_TEST(test_optional_device_state_403_never_rotates_token);
    RUN_TEST(test_library_parse_series_podcast_and_fallback);
    RUN_TEST(test_multi_device_and_volume_clamping);
    RUN_TEST(test_cover_png_decode_and_letterbox);
    RUN_TEST(test_summary_sidecar_enriches_from_content_endpoint);
    RUN_TEST(test_oauth_slow_down_and_urlencode_and_latin1);
    RUN_TEST(test_external_cover_url_and_jpeg_decode);

    printf("test_yoto_api: %d passed, %d failed\n",
           test_stats().passed, test_stats().failed);
    return test_stats().failed == 0 ? 0 : 1;
}
