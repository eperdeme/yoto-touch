// ota_update.cpp — Portable HTTPS OTA manifest parsing, version comparison,
// and platform dispatch (shared by ESP32-P4 firmware and host tests).
#include "ota_update.h"

#include <ArduinoJson.h>
#include <cctype>
#include <cstdlib>

#include "net/http_util.h"

namespace {

constexpr uint32_t kAppFlashOffset = 0x20000u;
constexpr size_t kMaxManifestBytes = 64 * 1024;

struct ParsedVersion {
    int parts[3] = {0, 0, 0};
    bool hasPrerelease = false;
    std::string prerelease;
};

ParsedVersion parseVersion(const std::string &raw) {
    ParsedVersion v;
    size_t i = 0;
    while (i < raw.size() && std::isspace((unsigned char)raw[i])) i++;
    if (i < raw.size() && (raw[i] == 'v' || raw[i] == 'V')) i++;

    std::string rest = raw.substr(i);
    // Strip trailing whitespace
    while (!rest.empty() && std::isspace((unsigned char)rest.back())) rest.pop_back();

    // Separate build metadata ('+')
    size_t plusPos = rest.find('+');
    if (plusPos != std::string::npos) {
        rest = rest.substr(0, plusPos);
    }

    // Separate prerelease suffix ('-')
    size_t dashPos = rest.find('-');
    std::string mainPart = rest;
    if (dashPos != std::string::npos) {
        mainPart = rest.substr(0, dashPos);
        v.hasPrerelease = true;
        v.prerelease = rest.substr(dashPos + 1);
    }

    int idx = 0;
    size_t pos = 0;
    while (pos < mainPart.size() && idx < 3) {
        size_t dot = mainPart.find('.', pos);
        std::string tok = (dot == std::string::npos)
                              ? mainPart.substr(pos)
                              : mainPart.substr(pos, dot - pos);
        v.parts[idx++] = tok.empty() ? 0 : (int)strtol(tok.c_str(), nullptr, 10);
        if (dot == std::string::npos) break;
        pos = dot + 1;
    }
    return v;
}

bool startsWith(const std::string &s, const char *prefix) {
    return s.rfind(prefix, 0) == 0;
}

bool isValidSha256Hex(const std::string &s) {
    if (s.size() != 64) return false;
    for (unsigned char c : s) {
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    }
    return true;
}

}  // namespace

int otaCompareVersions(const std::string &a, const std::string &b) {
    ParsedVersion va = parseVersion(a);
    ParsedVersion vb = parseVersion(b);
    for (int i = 0; i < 3; i++) {
        if (va.parts[i] != vb.parts[i]) {
            return (va.parts[i] < vb.parts[i]) ? -1 : 1;
        }
    }
    if (va.hasPrerelease != vb.hasPrerelease) {
        // Stable release (no prerelease suffix) is newer than prerelease.
        return va.hasPrerelease ? -1 : 1;
    }
    if (va.hasPrerelease && va.prerelease != vb.prerelease) {
        return (va.prerelease < vb.prerelease) ? -1 : 1;
    }
    return 0;
}

std::string otaResolveUrl(const std::string &baseUrl, const std::string &relPath) {
    if (relPath.empty()) return "";
    if (startsWith(relPath, "https://") || startsWith(relPath, "http://")) {
        return relPath;
    }

    // Strip query string and fragment from baseUrl.
    std::string clean = baseUrl;
    size_t qPos = clean.find_first_of("?#");
    if (qPos != std::string::npos) clean = clean.substr(0, qPos);

    if (relPath[0] == '/') {
        size_t schemeEnd = clean.find("://");
        if (schemeEnd != std::string::npos) {
            size_t pathStart = clean.find('/', schemeEnd + 3);
            std::string origin = (pathStart == std::string::npos) ? clean : clean.substr(0, pathStart);
            return origin + relPath;
        }
        return relPath;
    }

    size_t lastSlash = clean.rfind('/');
    if (lastSlash == std::string::npos) {
        return relPath;
    }
    return clean.substr(0, lastSlash + 1) + relPath;
}

bool otaParseManifest(const std::string &json, const std::string &manifestUrl,
                      const std::string &currentVersion, OtaCheckResult &out,
                      bool allowPrerelease) {
    out = OtaCheckResult{};
    out.currentVersion = currentVersion;

    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, json);
    if (err) {
        out.error = "Invalid manifest JSON";
        return false;
    }

    const char *ver = doc["version"] | "";
    if (!ver[0]) {
        out.error = "Manifest missing version";
        return false;
    }

    JsonArray builds = doc["builds"].as<JsonArray>();
    if (builds.isNull()) {
        out.error = "Manifest missing builds";
        return false;
    }

    const char *appPath = nullptr;
    const char *appSha = nullptr;
    bool foundChip = false;
    for (JsonObject build : builds) {
        const char *chip = build["chipFamily"] | "";
        if (std::string(chip) != "ESP32-P4") continue;
        foundChip = true;
        JsonArray parts = build["parts"].as<JsonArray>();
        for (JsonObject part : parts) {
            uint32_t offset = part["offset"] | 0u;
            if (offset == kAppFlashOffset) {
                const char *p = part["path"] | "";
                if (p[0]) {
                    appPath = p;
                    const char *sha = part["sha256"] | "";
                    if (sha[0]) appSha = sha;
                    break;
                }
            }
        }
        if (appPath) break;
    }

    if (!foundChip) {
        out.error = "No ESP32-P4 build in manifest";
        return false;
    }
    if (!appPath) {
        out.error = "Manifest missing app binary at 0x20000";
        return false;
    }

    if (appSha) {
        std::string shaStr(appSha);
        for (char &ch : shaStr) ch = (char)std::tolower((unsigned char)ch);
        if (!isValidSha256Hex(shaStr)) {
            out.error = "Invalid SHA-256 in manifest";
            return false;
        }
        out.expectedSha256 = std::move(shaStr);
    }

    std::string resolved = otaResolveUrl(manifestUrl, appPath);
    if (!startsWith(resolved, "https://")) {
        out.error = "HTTPS required for firmware URL";
        return false;
    }

    out.ok = true;
    out.latestVersion = ver;
    out.firmwareUrl = std::move(resolved);
    out.updateAvailable = allowPrerelease
                              ? (out.latestVersion != currentVersion)
                              : (otaCompareVersions(out.latestVersion, currentVersion) > 0);
    return true;
}

OtaCheckResult otaCheckForUpdate(const std::string &manifestUrl, bool allowPrerelease) {
    OtaCheckResult out;
    out.currentVersion = YOTO_TOUCH_VERSION;

    HttpResponse res = httpGet(manifestUrl, {{"Cache-Control", "no-cache"}}, 15000, kMaxManifestBytes);
    if (res.status < 0) {
        out.error = "Network error";
        return out;
    }
    if (res.status != 200) {
        out.error = "HTTP " + std::to_string(res.status);
        return out;
    }

    std::string body(res.body.data(), res.body.size());
    otaParseManifest(body, manifestUrl, YOTO_TOUCH_VERSION, out, allowPrerelease);
    return out;
}

bool otaPerformUpdate(const std::string &firmwareUrl, const OtaProgressCb &onProgress,
                      std::string &outError, const std::string &expectedSha256) {
    if (!startsWith(firmwareUrl, "https://")) {
        outError = "HTTPS required";
        return false;
    }
    // Release any cached cover CDN / API TLS sessions before allocating the OTA TLS session.
    httpCloseKeepAlive();
    return ota_platform_flash(firmwareUrl, onProgress, outError, expectedSha256);
}

void otaConfirmRunningApp() {
    ota_platform_confirm_app();
}

OtaPartitionInfo otaGetPartitionInfo() {
    return ota_platform_partition_info();
}
