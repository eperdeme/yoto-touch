// test_real_fixtures.cpp — Optional regression tests against REAL Yoto JSON
// exported from your own device (web installer → Diagnostics → Export Full
// Library, or per-card "Fetch Live /content/" downloads).
//
// Drop files into tools/emu/fixtures/real/ (gitignored — contains your library):
//   * yoto-library-export.json / yoto-library-full-export.json
//       {"library": <GET /card/family/library>, "content": {"<cardId>": <GET /content/id>}}
//   * any raw GET /card/family/library body  ({"cards": [...]})
//   * any single GET /content/<id> body       ({"card": {...}})
//
// Every file is replayed through the real firmware parsers (yotoFetchLibrary,
// yotoFetchCardDetail) and app_state series/author grouping. With no files
// present the suite prints SKIP and passes, so CI stays green.
#include "test_harness.h"

#include <ArduinoJson.h>
#include <dirent.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <unistd.h>
#include <vector>

#include "app/app_state.h"
#include "app/device_config.h"
#include "host_board.h"
#include "host_http.h"
#include "host_runtime.h"
#include "net/yoto_api.h"
#include "storage/sd_cache.h"

namespace {

std::string s_fixtureDir;
int s_filesSeen = 0;

std::string readFile(const std::string &path) {
    std::ifstream f(path, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

std::vector<std::string> listJsonFiles(const std::string &dir) {
    std::vector<std::string> out;
    DIR *d = opendir(dir.c_str());
    if (!d) return out;
    while (dirent *e = readdir(d)) {
        std::string n = e->d_name;
        if (n.size() > 5 && n.compare(n.size() - 5, 5, ".json") == 0) out.push_back(dir + "/" + n);
    }
    closedir(d);
    std::sort(out.begin(), out.end());
    return out;
}

void resetEnv(const char *tag) {
    char dir[128];
    snprintf(dir, sizeof(dir), "/tmp/yoto_test_real_%s_%d", tag, (int)getpid());
    std::string cmd = std::string("rm -rf ") + dir + " && mkdir -p " + dir;
    if (system(cmd.c_str()) != 0) abort();

    host_runtime_reset();
    host_set_fast_delays(true);
    host_http_reset();
    host_sd_set_root(dir);
    host_sd_set_mounted(true);
    sdcache::begin();
    device_config_init();
    host_nvs_set_str("yoto_auth", "refresh", "ref-real");
    host_nvs_set_str("yoto_auth", "access", "acc-real");
    yotoApiInit();
    app_state_init();
}

HttpResponse jsonResponse(int status, const std::string &body) {
    HttpResponse r;
    r.status = status;
    r.body.assign(body.data(), body.size());
    return r;
}

// Install a mock that serves the given library body and per-card /content bodies.
void installRealMocks(const std::string &libraryJson,
                      const std::map<std::string, std::string> &contentById) {
    host_http_set_handler([libraryJson, contentById](const HttpCall &c) -> HttpResponse {
        if (c.url.find("/oauth/token") != std::string::npos) {
            return jsonResponse(200, "{\"access_token\":\"acc-real\",\"refresh_token\":\"ref-real\",\"expires_in\":3600}");
        }
        if (c.url.find("/card/family/library") != std::string::npos) {
            return libraryJson.empty() ? jsonResponse(404, "") : jsonResponse(200, libraryJson);
        }
        size_t p = c.url.find("/content/");
        if (p != std::string::npos) {
            std::string id = c.url.substr(p + 9);
            size_t q = id.find_first_of("?/");
            if (q != std::string::npos) id = id.substr(0, q);
            auto it = contentById.find(id);
            if (it != contentById.end()) return jsonResponse(200, it->second);
        }
        return jsonResponse(404, "");
    });
}

std::vector<CardMeta> toMetas(const YotoCardList &cards) {
    std::vector<CardMeta> metas;
    metas.reserve(cards.size());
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
        metas.push_back(std::move(m));
    }
    return metas;
}

bool checkLibrary(const std::string &label, const std::string &libraryJson, size_t expectedRawCards) {
    resetEnv("lib");
    installRealMocks(libraryJson, {});

    YotoCardList cards;
    TEST_ASSERT(yotoFetchLibrary(cards));
    TEST_ASSERT(!cards.empty());
    if (expectedRawCards > 0) {
        // Parser may legitimately drop id-less entries, but never more than a handful.
        TEST_ASSERT(cards.size() <= expectedRawCards);
        TEST_ASSERT(cards.size() + 2 >= expectedRawCards);
    }

    size_t longestTitle = 0, longestSeries = 0, withSeries = 0, withAuthor = 0, withCover = 0;
    std::string longestSeriesName;
    for (const YotoCard &c : cards) {
        TEST_ASSERT(!c.cardId.empty());
        TEST_ASSERT(!c.title.empty());
        longestTitle = std::max(longestTitle, c.title.size());
        if (!c.series.empty()) {
            withSeries++;
            if (c.series.size() > longestSeries) {
                longestSeries = c.series.size();
                longestSeriesName = c.series;
            }
        }
        if (!c.author.empty()) withAuthor++;
        if (!c.coverUrl.empty()) withCover++;
    }

    app_state_replace_library(toMetas(cards));
    auto series = app_state_build_series(true);
    auto authors = app_state_build_authors();
    for (const auto &s : series) {
        TEST_ASSERT(s.count >= 2);
        TEST_ASSERT_EQ((size_t)s.count, s.cards.size());
    }
    g_app.currentSource.clear();
    g_app.currentAuthor.clear();
    g_app.currentSeries.clear();
    app_state_apply_view(0);
    TEST_ASSERT_EQ(g_app.visibleCardIdx.size(), cards.size());

    printf("  [real] %s: %zu cards, %zu series, %zu authors | series-tagged=%zu author=%zu cover=%zu | "
           "longest title=%zu chars, longest series=%zu chars (\"%s\")\n",
           label.c_str(), cards.size(), series.size(), authors.size(), withSeries, withAuthor,
           withCover, longestTitle, longestSeries, longestSeriesName.c_str());
    return true;
}

bool checkContent(const std::string &label, const std::string &cardId, const std::string &contentJson) {
    resetEnv("content");
    installRealMocks("{\"cards\":[]}", {{cardId, contentJson}});

    JsonDocument doc;
    TEST_ASSERT(!deserializeJson(doc, contentJson));
    JsonArrayConst rawChapters = doc["card"]["content"]["chapters"].as<JsonArrayConst>();
    size_t rawChapterCount = rawChapters.isNull() ? 0 : rawChapters.size();

    YotoCardDetail det;
    TEST_ASSERT(yotoFetchCardDetail(cardId, det));
    if (rawChapterCount > 0) {
        TEST_ASSERT(!det.chapters.empty());
        TEST_ASSERT(det.chapters.size() <= rawChapterCount);
        for (const auto &ch : det.chapters) TEST_ASSERT(!ch.title.empty());
    }
    printf("  [real] %s (%s): %zu/%zu chapters, desc=%zu chars, series=\"%s\" #%d\n",
           label.c_str(), cardId.c_str(), det.chapters.size(), rawChapterCount,
           det.description.size(), det.series.c_str(), det.sequenceNumber);
    return true;
}

}  // namespace

static bool test_real_fixtures() {
    for (const std::string &path : listJsonFiles(s_fixtureDir)) {
        std::string raw = readFile(path);
        std::string label = path.substr(path.find_last_of('/') + 1);
        JsonDocument doc;
        if (deserializeJson(doc, raw)) {
            fprintf(stderr, "  [FAIL] %s is not valid JSON\n", label.c_str());
            return false;
        }
        s_filesSeen++;

        if (doc["library"].is<JsonObjectConst>()) {
            // Web installer export: {"library": {...}, "content": {id: {...}}}
            std::string lib;
            serializeJson(doc["library"], lib);
            size_t rawCards = doc["library"]["cards"].is<JsonArrayConst>()
                                  ? doc["library"]["cards"].size() : 0;
            if (!checkLibrary(label, lib, rawCards)) return false;
            JsonObjectConst content = doc["content"].as<JsonObjectConst>();
            if (!content.isNull()) {
                for (JsonPairConst kv : content) {
                    if (kv.value().isNull()) continue;
                    std::string body;
                    serializeJson(kv.value(), body);
                    if (!checkContent(label, kv.key().c_str(), body)) return false;
                }
            }
        } else if (doc["cards"].is<JsonArrayConst>()) {
            if (!checkLibrary(label, raw, doc["cards"].size())) return false;
        } else if (doc["card"].is<JsonObjectConst>()) {
            const char *id = doc["card"]["cardId"] | "";
            TEST_ASSERT(id[0]);
            if (!checkContent(label, id, raw)) return false;
        } else {
            printf("  [real] %s: unrecognised shape, ignored\n", label.c_str());
            s_filesSeen--;
        }
    }
    return true;
}

int main() {
    const char *dir = getenv("YOTO_REAL_FIXTURES");
    s_fixtureDir = dir ? dir : "";
    if (s_fixtureDir.empty() || listJsonFiles(s_fixtureDir).empty()) {
        printf("test_real_fixtures: SKIP (no JSON in %s)\n",
               s_fixtureDir.empty() ? "$YOTO_REAL_FIXTURES" : s_fixtureDir.c_str());
        fflush(stdout);
        _exit(0);
    }

    RUN_TEST(test_real_fixtures);
    printf("test_real_fixtures: %d files, %d passed, %d failed\n",
           s_filesSeen, test_stats().passed, test_stats().failed);
    fflush(stdout);
    _exit(test_stats().failed == 0 ? 0 : 1);
}
