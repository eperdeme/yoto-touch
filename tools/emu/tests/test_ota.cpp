// test_ota.cpp — Unit tests for OTA version comparison, URL resolution,
// ESP Web Tools manifest parsing, HTTP update check, and platform hooks.
#include "test_harness.h"

#include <cstdio>
#include <string>
#include <vector>

#include "app/config.h"
#include "host_http.h"
#include "host_ota.h"
#include "host_runtime.h"
#include "net/ota_update.h"

static bool test_compare_versions() {
    TEST_ASSERT_EQ(otaCompareVersions("2.0.2", "2.0.2"), 0);
    TEST_ASSERT_EQ(otaCompareVersions("v2.0.2", "2.0.2"), 0);
    TEST_ASSERT_EQ(otaCompareVersions("V2.1", "2.1.0"), 0);
    TEST_ASSERT(otaCompareVersions("2.0.3", "2.0.2") > 0);
    TEST_ASSERT(otaCompareVersions("2.10.0", "2.2.0") > 0);
    TEST_ASSERT(otaCompareVersions("3.0.0", "2.9.9") > 0);
    TEST_ASSERT(otaCompareVersions("2.0.1", "2.0.2") < 0);
    TEST_ASSERT(otaCompareVersions("2.0.3", "2.0.3-dev+abc1234") > 0);
    TEST_ASSERT(otaCompareVersions("2.0.3-dev+abc1234", "2.0.3") < 0);
    TEST_ASSERT_EQ(otaCompareVersions("2.0.3+meta1", "2.0.3+meta2"), 0);
    return true;
}

static bool test_resolve_url() {
    std::string base = "https://eperdeme.github.io/yoto-touch/stable/manifest.json?v=1234";
    TEST_ASSERT_STR_EQ(
        otaResolveUrl(base, "firmware/yoto_touch.bin?v=abcd"),
        "https://eperdeme.github.io/yoto-touch/stable/firmware/yoto_touch.bin?v=abcd");
    TEST_ASSERT_STR_EQ(
        otaResolveUrl(base, "/releases/yoto_touch.bin"),
        "https://eperdeme.github.io/releases/yoto_touch.bin");
    TEST_ASSERT_STR_EQ(
        otaResolveUrl(base, "https://cdn.example.com/fw.bin"),
        "https://cdn.example.com/fw.bin");
    return true;
}

static bool test_parse_manifest() {
    const std::string manifestUrl = "https://eperdeme.github.io/yoto-touch/stable/manifest.json";
    const std::string validJson = R"json({
        "name": "yoto-touch (Stable)",
        "version": "2.1.0",
        "new_install_prompt_erase": true,
        "builds": [{
            "chipFamily": "ESP32-P4",
            "parts": [
                {"path": "firmware/bootloader.bin?v=1111", "offset": 8192},
                {"path": "firmware/partition-table.bin?v=2222", "offset": 32768},
                {"path": "firmware/ota_data_initial.bin?v=3333", "offset": 61440},
                {"path": "firmware/yoto_touch.bin?v=4444", "offset": 131072}
            ]
        }]
    })json";

    OtaCheckResult res;
    TEST_ASSERT(otaParseManifest(validJson, manifestUrl, "2.0.2", res));
    TEST_ASSERT(res.ok);
    TEST_ASSERT(res.updateAvailable);
    TEST_ASSERT_STR_EQ(res.currentVersion, "2.0.2");
    TEST_ASSERT_STR_EQ(res.latestVersion, "2.1.0");
    TEST_ASSERT_STR_EQ(res.firmwareUrl,
                       "https://eperdeme.github.io/yoto-touch/stable/firmware/yoto_touch.bin?v=4444");

    // Equal version -> not available
    TEST_ASSERT(otaParseManifest(validJson, manifestUrl, "2.1.0", res));
    TEST_ASSERT(res.ok);
    TEST_ASSERT(!res.updateAvailable);

    // Older remote version -> not available
    TEST_ASSERT(otaParseManifest(validJson, manifestUrl, "3.0.0", res));
    TEST_ASSERT(res.ok);
    TEST_ASSERT(!res.updateAvailable);

    // Wrong chipFamily
    const std::string wrongChip = R"({"version":"2.1.0","builds":[{"chipFamily":"ESP32-S3","parts":[{"path":"a.bin","offset":131072}]}]})";
    TEST_ASSERT(!otaParseManifest(wrongChip, manifestUrl, "2.0.2", res));
    TEST_ASSERT(!res.ok);

    // Missing app part at 0x20000
    const std::string missingApp = R"({"version":"2.1.0","builds":[{"chipFamily":"ESP32-P4","parts":[{"path":"bl.bin","offset":8192}]}]})";
    TEST_ASSERT(!otaParseManifest(missingApp, manifestUrl, "2.0.2", res));
    TEST_ASSERT(!res.ok);

    // Non-HTTPS URL rejected
    const std::string httpUrl = R"({"version":"2.1.0","builds":[{"chipFamily":"ESP32-P4","parts":[{"path":"http://example.com/app.bin","offset":131072}]}]})";
    TEST_ASSERT(!otaParseManifest(httpUrl, manifestUrl, "2.0.2", res));
    TEST_ASSERT(!res.ok);

    // Malformed JSON
    TEST_ASSERT(!otaParseManifest("{not json", manifestUrl, "2.0.2", res));
    TEST_ASSERT(!res.ok);

    // Valid SHA-256 + Unstable prerelease check
    const std::string sha = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    const std::string shaJson = std::string(R"({"version":"2.1.1-dev+abc1234","builds":[{"chipFamily":"ESP32-P4","parts":[{"path":"firmware/yoto_touch.bin?v=0123456789abcdef","offset":131072,"sha256":")") + sha + R"("}]}]})";
    TEST_ASSERT(otaParseManifest(shaJson, manifestUrl, "2.1.1", res, false));
    TEST_ASSERT(!res.updateAvailable);  // Stable channel ignores prerelease <= current
    TEST_ASSERT_STR_EQ(res.expectedSha256, sha);
    TEST_ASSERT(otaParseManifest(shaJson, manifestUrl, "2.1.1", res, true));
    TEST_ASSERT(res.updateAvailable);   // Unstable channel offers different build string
    TEST_ASSERT(otaParseManifest(shaJson, manifestUrl, "2.1.1-dev+abc1234", res, true));
    TEST_ASSERT(!res.updateAvailable);  // Same build -> up to date

    // Malformed SHA-256 rejected
    const std::string badShaJson = R"({"version":"2.2.0","builds":[{"chipFamily":"ESP32-P4","parts":[{"path":"firmware/yoto_touch.bin","offset":131072,"sha256":"tooshort"}]}]})";
    TEST_ASSERT(!otaParseManifest(badShaJson, manifestUrl, "2.1.1", res));
    TEST_ASSERT(!res.ok);
    return true;
}

static bool test_check_for_update_http() {
    host_runtime_reset();
    host_http_reset();
    host_ota_reset();

    int mockStatus = 200;
    std::string mockVersion = "9.9.9";
    host_http_set_handler([&](const HttpCall &) -> HttpResponse {
        HttpResponse r;
        r.status = mockStatus;
        if (mockStatus == 200) {
            std::string body = std::string("{\"version\":\"") + mockVersion +
                "\",\"builds\":[{\"chipFamily\":\"ESP32-P4\","
                "\"parts\":[{\"path\":\"firmware/yoto_touch.bin?v=deadbeef\",\"offset\":131072}]}]}";
            r.body.assign(body.data(), body.size());
        }
        return r;
    });

    OtaCheckResult res = otaCheckForUpdate();
    TEST_ASSERT(res.ok);
    TEST_ASSERT(res.updateAvailable);
    TEST_ASSERT_STR_EQ(res.latestVersion, "9.9.9");
    TEST_ASSERT_STR_EQ(res.firmwareUrl,
                       YOTO_WEB_INSTALLER_URL "stable/firmware/yoto_touch.bin?v=deadbeef");

    mockVersion = YOTO_TOUCH_VERSION;
    res = otaCheckForUpdate();
    TEST_ASSERT(res.ok);
    TEST_ASSERT(!res.updateAvailable);

    mockStatus = 500;
    res = otaCheckForUpdate();
    TEST_ASSERT(!res.ok);
    TEST_ASSERT_STR_EQ(res.error, "HTTP 500");

    mockStatus = -1;
    res = otaCheckForUpdate();
    TEST_ASSERT(!res.ok);
    TEST_ASSERT_STR_EQ(res.error, "Network error");
    return true;
}

static bool test_perform_update_and_partition_hooks() {
    host_runtime_reset();
    host_http_reset();
    host_ota_reset();

    // Non-HTTPS rejected before calling platform backend
    std::string err;
    TEST_ASSERT(!otaPerformUpdate("http://example.com/fw.bin", nullptr, err));
    TEST_ASSERT_EQ(host_ota_flash_calls().size(), 0u);
    TEST_ASSERT_EQ(host_http_keepalive_closes(), 0);

    std::vector<int> seenPct;
    host_ota_set_flash_handler([](const std::string &, const OtaProgressCb &cb, std::string &) {
        if (cb) {
            cb(25, 250, 1000);
            cb(75, 750, 1000);
            cb(100, 1000, 1000);
        }
        return true;
    });

    const std::string expectedSha = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
    TEST_ASSERT(otaPerformUpdate("https://eperdeme.github.io/yoto-touch/stable/firmware/yoto_touch.bin",
                                 [&](int pct, uint32_t, uint32_t) { seenPct.push_back(pct); },
                                 err, expectedSha));
    TEST_ASSERT_EQ(host_http_keepalive_closes(), 1);
    TEST_ASSERT_EQ(host_ota_flash_calls().size(), 1u);
    TEST_ASSERT_STR_EQ(host_ota_last_expected_sha256(), expectedSha);
    TEST_ASSERT_EQ(seenPct.size(), 3u);
    TEST_ASSERT_EQ(seenPct[0], 25);
    TEST_ASSERT_EQ(seenPct[1], 75);
    TEST_ASSERT_EQ(seenPct[2], 100);

    // Error propagation
    host_ota_set_flash_handler([](const std::string &, const OtaProgressCb &, std::string &outErr) {
        outErr = "Flash verify failed";
        return false;
    });
    TEST_ASSERT(!otaPerformUpdate("https://eperdeme.github.io/yoto-touch/stable/firmware/yoto_touch.bin",
                                  nullptr, err));
    TEST_ASSERT_STR_EQ(err, "Flash verify failed");

    // Partition info & rollback confirm
    host_ota_set_partition_info({"ota_1", "pending", true});
    OtaPartitionInfo pi = otaGetPartitionInfo();
    TEST_ASSERT_STR_EQ(pi.runningLabel, "ota_1");
    TEST_ASSERT(pi.pendingVerify);
    otaConfirmRunningApp();
    TEST_ASSERT_EQ(host_ota_confirm_count(), 1);
    pi = otaGetPartitionInfo();
    TEST_ASSERT(!pi.pendingVerify);
    TEST_ASSERT_STR_EQ(pi.stateLabel, "valid");
    return true;
}

int main() {
    RUN_TEST(test_compare_versions);
    RUN_TEST(test_resolve_url);
    RUN_TEST(test_parse_manifest);
    RUN_TEST(test_check_for_update_http);
    RUN_TEST(test_perform_update_and_partition_hooks);

    printf("test_ota: %d passed, %d failed\n",
           test_stats().passed, test_stats().failed);
    return test_stats().failed == 0 ? 0 : 1;
}
