// test_sd_cache.cpp — Unit tests for SD manifest v8, 160/320px cover caches,
// detail JSON sidecars, stats, and purge.
#include "test_harness.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unistd.h>
#include <vector>

#include "app/config.h"
#include "host_board.h"
#include "host_runtime.h"
#include "storage/sd_cache.h"

static std::string makeTempSd(const char *tag) {
    char dir[96];
    snprintf(dir, sizeof(dir), "/tmp/yoto_test_%s_%d", tag, (int)getpid());
    std::string cmd = std::string("rm -rf ") + dir + " && mkdir -p " + dir;
    if (system(cmd.c_str()) != 0) abort();
    return dir;
}

static bool test_manifest_v8_roundtrip_and_version_mismatch() {
    std::string sd = makeTempSd("sd1");
    host_runtime_reset();
    host_sd_set_root(sd);
    host_sd_set_mounted(true);
    TEST_ASSERT(sdcache::begin());

    std::vector<CardMeta> in;
    CardMeta a;
    a.id = "c1";
    a.title = "The Gruffalo";
    a.author = "Julia Donaldson";
    a.coverUrl = "https://cdn.yotoplay.com/c1.png";
    a.shareType = "yoto";
    a.playbackType = "story";
    a.series = "Gruffalo Tales";
    a.sequenceNumber = 1;
    a.duration = 1800;
    a.addedAt = "2026-10-01T10:00:00Z";
    a.lastPlayedAt = "2026-12-15T19:00:00Z";
    in.push_back(a);

    CardMeta b;
    b.id = "c2";
    b.title = "Bedtime Mix";
    b.shareType = "myo";
    b.playbackType = "music";
    b.sequenceNumber = -1;
    b.duration = 0;
    in.push_back(b);

    TEST_ASSERT(sdcache::saveManifest("sig-v8", in));

    std::string outSig;
    std::vector<CardMeta> out;
    TEST_ASSERT(sdcache::loadManifest(outSig, out));
    TEST_ASSERT_STR_EQ(outSig, "sig-v8");
    TEST_ASSERT_EQ(out.size(), 2u);
    TEST_ASSERT_STR_EQ(out[0].id, "c1");
    TEST_ASSERT_STR_EQ(out[0].series, "Gruffalo Tales");
    TEST_ASSERT_EQ(out[0].sequenceNumber, 1);
    TEST_ASSERT_EQ(out[0].duration, 1800);
    TEST_ASSERT_STR_EQ(out[0].lastPlayedAt, "2026-12-15T19:00:00Z");
    TEST_ASSERT_EQ(out[1].sequenceNumber, -1);

    // Corrupt version byte -> loadManifest must reject.
    std::string mpath = sd + "/yoto/manifest.bin";
    FILE *f = fopen(mpath.c_str(), "r+b");
    TEST_ASSERT(f != nullptr);
    uint8_t badVer = 8;
    fwrite(&badVer, 1, 1, f);
    fclose(f);
    TEST_ASSERT(!sdcache::loadManifest(outSig, out));

    // Re-save valid v9 manifest, then flip a payload bit -> CRC32 must reject.
    TEST_ASSERT(sdcache::saveManifest("sig-v9", in));
    TEST_ASSERT(sdcache::loadManifest(outSig, out));
    TEST_ASSERT_STR_EQ(outSig, "sig-v9");

    f = fopen(mpath.c_str(), "r+b");
    TEST_ASSERT(f != nullptr);
    TEST_ASSERT(fseek(f, 5, SEEK_SET) == 0);
    int origByte = fgetc(f);
    TEST_ASSERT(origByte != EOF);
    TEST_ASSERT(fseek(f, 5, SEEK_SET) == 0);
    fputc(origByte ^ 0x55, f);
    fclose(f);
    TEST_ASSERT(!sdcache::loadManifest(outSig, out));
    return true;
}

static bool test_path_safety_remove_and_prune_orphans() {
    std::string sd = makeTempSd("sd3");
    host_runtime_reset();
    host_sd_set_root(sd);
    host_sd_set_mounted(true);
    TEST_ASSERT(sdcache::begin());

    std::vector<uint8_t> cov(THUMB_BYTES, 0x22);
    // Reject path traversal / invalid characters
    TEST_ASSERT(!sdcache::saveCover("../escape", cov.data(), cov.size()));
    TEST_ASSERT(!sdcache::saveCover("a/b", cov.data(), cov.size()));
    TEST_ASSERT(!sdcache::hasCover("../escape"));
    TEST_ASSERT(!sdcache::saveDetailJson("../evil", "{}", 2));

    TEST_ASSERT(sdcache::saveCover("keep-1", cov.data(), cov.size()));
    TEST_ASSERT(sdcache::saveCover("drop-1", cov.data(), cov.size()));
    TEST_ASSERT(sdcache::saveDetailJson("keep-1", "{\"ok\":1}", 8));
    TEST_ASSERT(sdcache::saveDetailJson("drop-1", "{\"ok\":0}", 8));
    TEST_ASSERT(sdcache::saveDetailCover("drop-2", cov.data(), cov.size())); // size check doesn't matter for raw save

    size_t pruned = sdcache::pruneOrphans({"keep-1"});
    TEST_ASSERT_EQ(pruned, 3u);
    TEST_ASSERT(sdcache::hasCover("keep-1"));
    TEST_ASSERT(sdcache::hasDetailJson("keep-1"));
    TEST_ASSERT(!sdcache::hasCover("drop-1"));
    TEST_ASSERT(!sdcache::hasDetailJson("drop-1"));
    TEST_ASSERT(!sdcache::hasDetailCover("drop-2"));

    TEST_ASSERT(sdcache::removeCover("keep-1"));
    TEST_ASSERT(!sdcache::hasCover("keep-1"));
    TEST_ASSERT(sdcache::removeDetailJson("keep-1"));
    TEST_ASSERT(!sdcache::hasDetailJson("keep-1"));
    return true;
}

static bool test_covers_160_and_320_sidecars_and_purge() {
    std::string sd = makeTempSd("sd2");
    host_runtime_reset();
    host_sd_set_root(sd);
    host_sd_set_mounted(true);
    TEST_ASSERT(sdcache::begin());

    std::vector<uint8_t> cov160(THUMB_BYTES, 0x3A);
    std::vector<uint8_t> cov320(DETAIL_COVER_BYTES, 0x5C);
    cov160[0] = 0x12;
    cov160.back() = 0x9E;
    cov320[0] = 0x77;
    cov320.back() = 0x88;

    TEST_ASSERT(!sdcache::hasCover("card-a"));
    TEST_ASSERT(sdcache::saveCover("card-a", cov160.data(), cov160.size()));
    TEST_ASSERT(sdcache::hasCover("card-a"));

    TEST_ASSERT(!sdcache::hasDetailCover("card-a"));
    TEST_ASSERT(sdcache::saveDetailCover("card-a", cov320.data(), cov320.size()));
    TEST_ASSERT(sdcache::hasDetailCover("card-a"));

    std::vector<uint8_t> got160(THUMB_BYTES, 0);
    std::vector<uint8_t> got320(DETAIL_COVER_BYTES, 0);
    TEST_ASSERT(sdcache::loadCover("card-a", got160.data(), got160.size()));
    TEST_ASSERT(sdcache::loadDetailCover("card-a", got320.data(), got320.size()));
    TEST_ASSERT(memcmp(cov160.data(), got160.data(), THUMB_BYTES) == 0);
    TEST_ASSERT(memcmp(cov320.data(), got320.data(), DETAIL_COVER_BYTES) == 0);
    // Size mismatch rejected cleanly (without destroying valid THUMB_BYTES file on caller mismatch).
    TEST_ASSERT(!sdcache::loadCover("card-a", got160.data(), THUMB_BYTES - 2));
    TEST_ASSERT(sdcache::hasCover("card-a"));

    // Corrupt/truncated .565 cover file self-heals by unlinking on load attempt.
    std::string badPath = sd + "/yoto/covers160/bad-cov.565";
    FILE *bf = fopen(badPath.c_str(), "wb");
    TEST_ASSERT(bf != nullptr);
    uint8_t partial[32] = {1, 2, 3};
    fwrite(partial, 1, sizeof(partial), bf);
    fclose(bf);
    TEST_ASSERT(sdcache::hasCover("bad-cov"));
    TEST_ASSERT(!sdcache::loadCover("bad-cov", got160.data(), THUMB_BYTES));
    TEST_ASSERT(!sdcache::hasCover("bad-cov"));

    const char *json = "{\"cardId\":\"card-a\",\"title\":\"Test\"}";
    TEST_ASSERT(sdcache::saveDetailJson("card-a", json, strlen(json)));
    std::string loadedJson;
    TEST_ASSERT(sdcache::loadDetailJson("card-a", loadedJson));
    TEST_ASSERT_STR_EQ(loadedJson, json);

    TEST_ASSERT(sdcache::saveDetailsSignature("deadbeef"));
    std::string sig;
    TEST_ASSERT(sdcache::loadDetailsSignature(sig));
    TEST_ASSERT_STR_EQ(sig, "deadbeef");

    sdcache::Stats st;
    TEST_ASSERT(sdcache::stats(st));
    TEST_ASSERT_EQ(st.coverCount, 1u);
    TEST_ASSERT_EQ(st.detailCoverCount, 1u);
    TEST_ASSERT_EQ(st.coverBytes, (uint64_t)(THUMB_BYTES + DETAIL_COVER_BYTES));

    TEST_ASSERT(sdcache::purge());
    TEST_ASSERT(!sdcache::hasCover("card-a"));
    TEST_ASSERT(!sdcache::hasDetailCover("card-a"));
    TEST_ASSERT(!sdcache::loadDetailJson("card-a", loadedJson));
    return true;
}

int main() {
    RUN_TEST(test_manifest_v8_roundtrip_and_version_mismatch);
    RUN_TEST(test_covers_160_and_320_sidecars_and_purge);
    RUN_TEST(test_path_safety_remove_and_prune_orphans);

    printf("test_sd_cache: %d passed, %d failed\n",
           test_stats().passed, test_stats().failed);
    return test_stats().failed == 0 ? 0 : 1;
}
