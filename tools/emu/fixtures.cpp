// fixtures.cpp — Pure-C++ valid PNG generator + realistic Yoto API fixtures.
#include "fixtures.h"
#include "host_http.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace fixtures {

namespace {

uint32_t crc32Update(uint32_t crc, const uint8_t *data, size_t len) {
    crc = ~crc;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (int b = 0; b < 8; b++) {
            crc = (crc & 1) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
        }
    }
    return ~crc;
}

uint32_t adler32(const uint8_t *data, size_t len) {
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < len; i++) {
        a = (a + data[i]) % 65521u;
        b = (b + a) % 65521u;
    }
    return (b << 16) | a;
}

void pushBe32(std::vector<uint8_t> &out, uint32_t v) {
    out.push_back((uint8_t)(v >> 24));
    out.push_back((uint8_t)(v >> 16));
    out.push_back((uint8_t)(v >> 8));
    out.push_back((uint8_t)(v & 0xFF));
}

void pushChunk(std::vector<uint8_t> &png, const char type[4], const std::vector<uint8_t> &data) {
    pushBe32(png, (uint32_t)data.size());
    size_t typePos = png.size();
    png.insert(png.end(), type, type + 4);
    png.insert(png.end(), data.begin(), data.end());
    uint32_t crc = crc32Update(0, png.data() + typePos, 4 + data.size());
    pushBe32(png, crc);
}

int queryWidthOrDefault(const std::string &url, int def) {
    size_t pos = url.find("width=");
    if (pos == std::string::npos) return def;
    int v = atoi(url.c_str() + pos + 6);
    return v > 0 ? v : def;
}

uint32_t hashStr(const std::string &s) {
    uint32_t h = 2166136261u;
    for (unsigned char c : s) { h ^= c; h *= 16777619u; }
    return h;
}

}  // namespace

std::vector<uint8_t> makeCardPng(int w, int h,
                                 uint8_t r1, uint8_t g1, uint8_t b1,
                                 uint8_t r2, uint8_t g2, uint8_t b2,
                                 uint8_t alpha) {
    std::vector<uint8_t> raw;
    raw.reserve((size_t)h * (1 + (size_t)w * 4));
    for (int y = 0; y < h; y++) {
        raw.push_back(0);  // filter type 0 (None)
        for (int x = 0; x < w; x++) {
            bool stripe = ((x + y) / 16) % 2 == 0;
            bool border = (x < 6 || y < 6 || x >= w - 6 || y >= h - 6);
            bool badge  = (x > w / 4 && x < (3 * w) / 4 && y > h / 3 && y < (2 * h) / 3);
            uint8_t r = border ? r2 : (badge ? 245 : (stripe ? r1 : (uint8_t)((r1 + r2) / 2)));
            uint8_t g = border ? g2 : (badge ? 245 : (stripe ? g1 : (uint8_t)((g1 + g2) / 2)));
            uint8_t b = border ? b2 : (badge ? 245 : (stripe ? b1 : (uint8_t)((b1 + b2) / 2)));
            raw.push_back(r);
            raw.push_back(g);
            raw.push_back(b);
            raw.push_back(alpha);
        }
    }

    // Wrap raw scanlines in zlib stored (uncompressed) DEFLATE blocks.
    std::vector<uint8_t> idat;
    idat.push_back(0x78);  // CMF
    idat.push_back(0x01);  // FLG
    size_t offset = 0;
    while (offset < raw.size()) {
        size_t chunk = std::min((size_t)65535, raw.size() - offset);
        bool finalBlock = (offset + chunk == raw.size());
        idat.push_back(finalBlock ? 0x01 : 0x00);
        uint16_t len = (uint16_t)chunk;
        uint16_t nlen = (uint16_t)(~len);
        idat.push_back((uint8_t)(len & 0xFF));
        idat.push_back((uint8_t)(len >> 8));
        idat.push_back((uint8_t)(nlen & 0xFF));
        idat.push_back((uint8_t)(nlen >> 8));
        idat.insert(idat.end(), raw.begin() + offset, raw.begin() + offset + chunk);
        offset += chunk;
    }
    pushBe32(idat, adler32(raw.data(), raw.size()));

    std::vector<uint8_t> png = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    std::vector<uint8_t> ihdr;
    pushBe32(ihdr, (uint32_t)w);
    pushBe32(ihdr, (uint32_t)h);
    ihdr.push_back(8);   // bit depth
    ihdr.push_back(6);   // RGBA
    ihdr.push_back(0);
    ihdr.push_back(0);
    ihdr.push_back(0);
    pushChunk(png, "IHDR", ihdr);
    pushChunk(png, "IDAT", idat);
    pushChunk(png, "IEND", {});
    return png;
}

std::string sampleLibraryJson() {
    struct Entry {
        const char *id;
        const char *title;
        const char *author;
        const char *share;
        const char *playback;
        const char *note;
        int dur;
        const char *added;
        const char *played;
    };
    static const Entry kCards[] = {
        {"card-01", "The Gruffalo", "Julia Donaldson", "yoto", "story", "Gruffalo Tales #1", 1800, "2026-10-01T10:00:00Z", "2026-12-15T19:00:00Z"},
        {"card-02", "The Gruffalo's Child", "Julia Donaldson", "yoto", "story", "Gruffalo Tales #2", 1620, "2026-10-02T10:00:00Z", ""},
        {"card-03", "Room on the Broom", "Julia Donaldson", "yoto", "story", "", 1500, "2026-10-03T10:00:00Z", ""},
        {"card-04", "Harry Potter 1", "J.K. Rowling", "yoto", "story", "Wizarding World #1", 30600, "2026-09-01T10:00:00Z", "2026-12-14T19:00:00Z"},
        {"card-05", "Harry Potter 2", "J.K. Rowling", "yoto", "story", "Wizarding World #2", 33400, "2026-09-02T10:00:00Z", ""},
        {"card-06", "Harry Potter 3", "J.K. Rowling", "yoto", "story", "Wizarding World #3", 43200, "2026-09-03T10:00:00Z", ""},
        {"card-07", "Yoto Daily", "Jake Harris", "yoto", "podcast", "", 600, "2026-12-10T08:00:00Z", "2026-12-16T08:00:00Z"},
        {"card-08", "Brains On! Science", "American Public Media", "yoto", "podcast", "", 1500, "2026-11-20T08:00:00Z", ""},
        {"card-09", "Bedtime Stories by Mum", "Mum", "myo", "story", "Family Bedtime #1", 900, "2026-12-01T20:00:00Z", ""},
        {"card-10", "Road Trip Mix", "Dad", "myo", "music", "", 2400, "2026-11-05T12:00:00Z", ""},
        {"card-11", "Charlotte's Web", "E.B. White", "yoto", "story", "", 13200, "2026-08-15T10:00:00Z", ""},
        {"card-12", "Matilda", "Roald Dahl", "yoto", "story", "Astrid and the Space Cadets Adventures #1", 15400, "2026-08-16T10:00:00Z", ""},
        {"card-13", "The BFG", "Roald Dahl", "yoto", "story", "Astrid and the Space Cadets Adventures #2", 16200, "2026-08-17T10:00:00Z", ""},
        {"card-14", "Charlie and the Chocolate Factory", "Roald Dahl", "yoto", "story", "Astrid and the Space Cadets Adventures #3", 12100, "2026-08-18T10:00:00Z", ""},
        {"card-15", "Winnie the Pooh", "A.A. Milne", "yoto", "story", "", 7200, "2026-07-01T10:00:00Z", ""},
        {"card-16", "Paddington Bear", "Michael Bond", "yoto", "story", "", 8400, "2026-07-02T10:00:00Z", ""},
        {"card-17", "Zog and the Flying Doctors", "Julia Donaldson", "yoto", "story", "", 1440, "2026-07-03T10:00:00Z", ""},
        {"card-18", "Stick Man", "Julia Donaldson", "yoto", "story", "", 1320, "2026-07-04T10:00:00Z", ""},
        {"card-19", "Grandpa's Folk Songs", "Grandpa", "myo", "music", "Family Bedtime #2", 1200, "2026-12-05T10:00:00Z", ""},
        {"card-20", "Wow in the World", "Tinkercast", "yoto", "podcast", "", 1800, "2026-11-25T10:00:00Z", ""},
        {"card-21", "Alice in Wonderland", "Lewis Carroll", "yoto", "story", "", 9600, "2026-06-01T10:00:00Z", ""},
        {"card-22", "Peter Rabbit", "Beatrix Potter", "yoto", "story", "", 4800, "2026-06-02T10:00:00Z", ""},
    };

    std::string json = "{\"cards\":[";
    bool first = true;
    for (const auto &c : kCards) {
        if (!first) json += ',';
        first = false;
        char buf[1024];
        snprintf(buf, sizeof(buf),
                 "{\"cardId\":\"%s\",\"shareType\":\"%s\",\"playbackType\":\"%s\","
                 "\"title\":\"%s\",\"createdAt\":\"%s\",\"lastPlayedAt\":\"%s\","
                 "\"metadata\":{\"author\":\"%s\",\"note\":\"%s\",\"duration\":%d,"
                 "\"description\":\"Follow %s on an unforgettable audio adventure — full of music, voices, and sound effects.\","
                 "\"cover\":{\"imageL\":\"https://cdn.yotoplay.com/covers/%s.png\"}},"
                 "\"content\":{\"chapters\":["
                 "{\"key\":\"01\",\"title\":\"Arrival — Into the Woods\",\"duration\":420,\"tracks\":[{}]},"
                 "{\"key\":\"02\",\"title\":\"The Owl’s Tea House\",\"duration\":540,\"tracks\":[{}]},"
                 "{\"key\":\"03\",\"title\":\"A Midnight Feast\",\"duration\":480,\"tracks\":[{}]}"
                 "]}}",
                 c.id, c.share, c.playback, c.title, c.added, c.played,
                 c.author, c.note, c.dur, c.title, c.id);
        json += buf;
    }
    json += "]}";
    return json;
}

std::string sampleCardDetailJson(const std::string &cardId) {
    char buf[1280];
    snprintf(buf, sizeof(buf),
             "{\"card\":{\"cardId\":\"%s\",\"metadata\":{\"author\":\"Julia Donaldson\","
             "\"narrator\":\"Imelda Staunton\",\"genre\":\"Stories\","
             "\"series\":\"Gruffalo Tales\",\"sequence_number\":1,\"duration\":1800,"
             "\"description\":\"A clever mouse takes a stroll through the deep dark wood — and outwits every hungry creature.\"},"
             "\"content\":{\"chapters\":["
             "{\"key\":\"01\",\"title\":\"Deep Dark Wood\",\"duration\":600,\"tracks\":[{},{}]},"
             "{\"key\":\"02\",\"title\":\"The Snake’s Logpile\",\"duration\":600,\"tracks\":[{}]},"
             "{\"key\":\"03\",\"title\":\"Gruffalo Crumble\",\"duration\":600,\"tracks\":[{}]}"
             "]}}}",
             cardId.c_str());
    return buf;
}

std::string sampleDevicesJson() {
    return "{\"devices\":["
           "{\"deviceId\":\"dev-bedroom\",\"name\":\"Bedroom Yoto\",\"online\":true},"
           "{\"deviceId\":\"dev-living\",\"name\":\"Living Room Mini\",\"online\":false}"
           "]}";
}

std::string sampleDeviceConfigJson(int maxVol) {
    char buf[128];
    snprintf(buf, sizeof(buf),
             "{\"config\":{\"maxVolumeLimit\":%d,\"nightMaxVolumeLimit\":40,\"volumeLevel\":45}}",
             maxVol);
    return buf;
}

std::string sampleDeviceStatusJson(int currentVol, int dayMode,
                                   const char *activeCard, const char *playback) {
    char buf[256];
    snprintf(buf, sizeof(buf),
             "{\"status\":{\"dayMode\":%d,\"userVolumePercentage\":%d,"
             "\"batteryLevelPercentage\":88,\"isOnline\":true,"
             "\"activeCard\":\"%s\",\"playbackStatus\":\"%s\"}}",
             dayMode, currentVol, activeCard ? activeCard : "", playback ? playback : "playing");
    return buf;
}

void installDefaultHttpMocks() {
    host_http_set_handler([](const HttpCall &c) -> HttpResponse {
        HttpResponse r;
        if (c.url.find("/oauth/device/code") != std::string::npos) {
            r.status = 200;
            r.body = "{\"device_code\":\"dev-code-1\",\"user_code\":\"ABCD-1234\","
                     "\"verification_uri\":\"https://yoto.io/link\","
                     "\"verification_uri_complete\":\"https://yoto.io/link?user_code=ABCD-1234\","
                     "\"interval\":1,\"expires_in\":300}";
            return r;
        }
        if (c.url.find("/oauth/token") != std::string::npos) {
            r.status = 200;
            r.body = "{\"access_token\":\"acc-1\",\"refresh_token\":\"ref-1\",\"expires_in\":3600}";
            return r;
        }
        if (c.url.find("/device-v2/devices/mine") != std::string::npos) {
            r.status = 200;
            r.body = sampleDevicesJson().c_str();
            return r;
        }
        if (c.url.find("/config") != std::string::npos) {
            r.status = 200;
            r.body = sampleDeviceConfigJson().c_str();
            return r;
        }
        if (c.url.find("/status") != std::string::npos) {
            r.status = 200;
            r.body = sampleDeviceStatusJson().c_str();
            return r;
        }
        if (c.url.find("/card/family/library") != std::string::npos) {
            r.status = 200;
            r.body = sampleLibraryJson().c_str();
            return r;
        }
        if (c.url.find("/content/") != std::string::npos) {
            r.status = 200;
            r.body = sampleCardDetailJson("card-01").c_str();
            return r;
        }
        if (c.url.find("/command/") != std::string::npos) {
            r.status = 200;
            r.body = "{\"ok\":true}";
            return r;
        }
        r.status = 404;
        return r;
    });

    host_http_set_download_handler([](const std::string &url, const HttpHeaders &) -> MockBinResponse {
        int sz = queryWidthOrDefault(url, 160);
        uint32_t h = hashStr(url.substr(0, url.find('?')));
        uint8_t r1 = (uint8_t)(60 + (h & 0x7F));
        uint8_t g1 = (uint8_t)(60 + ((h >> 8) & 0x7F));
        uint8_t b1 = (uint8_t)(80 + ((h >> 16) & 0x7F));
        uint8_t r2 = (uint8_t)(30 + ((h >> 4) & 0x3F));
        uint8_t g2 = (uint8_t)(30 + ((h >> 12) & 0x3F));
        uint8_t b2 = (uint8_t)(40 + ((h >> 20) & 0x3F));
        return {200, makeCardPng(sz, sz, r1, g1, b1, r2, g2, b2)};
    });
}

}  // namespace fixtures
