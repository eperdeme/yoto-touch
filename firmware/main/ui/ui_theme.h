#pragma once
// Design tokens & small pure helpers for the 1024x600 9" Yoto Touch UI.

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include "lvgl.h"

namespace theme {

static constexpr uint32_t kBgCanvas    = 0x0B1018;
static constexpr uint32_t kBgBar       = 0x131B26;
static constexpr uint32_t kBgCard      = 0x1A2332;
static constexpr uint32_t kBgElevated  = 0x222D3F;
static constexpr uint32_t kBorderMuted = 0x2D3A4F;

static constexpr uint32_t kTextPrimary = 0xF0F4F8;
static constexpr uint32_t kTextMuted   = 0x8B9AB0;
static constexpr uint32_t kTextDim     = 0x5C6B80;

static constexpr uint32_t kAccentBlue   = 0x3B82F6;
static constexpr uint32_t kAccentGreen  = 0x22C55E;
static constexpr uint32_t kAccentPurple = 0x8B5CF6;
static constexpr uint32_t kAccentAmber  = 0xF59E0B;
static constexpr uint32_t kAccentRed    = 0xEF4444;

inline uint16_t hue_for_id(const char *id) {
    uint32_t h = 2166136261u;
    for (const char *p = id; p && *p; ++p) {
        h ^= (uint8_t)*p;
        h *= 16777619u;
    }
    return (uint16_t)(h % 360);
}

inline void accent_for_card(const char *cardId, uint32_t coverAccentRgb,
                            lv_color_t &outAccent, lv_color_t &outBgTop) {
    if (coverAccentRgb != 0) {
        int r = (int)((coverAccentRgb >> 16) & 0xFF);
        int g = (int)((coverAccentRgb >> 8) & 0xFF);
        int b = (int)(coverAccentRgb & 0xFF);
        int mx = std::max(r, std::max(g, b));
        int br = r, bg = g, bb = b;
        if (mx > 0 && mx < 170) {
            br = std::min(255, (r * 200) / mx);
            bg = std::min(255, (g * 200) / mx);
            bb = std::min(255, (b * 200) / mx);
        }
        outAccent = lv_color_make((uint8_t)br, (uint8_t)bg, (uint8_t)bb);
        outBgTop = lv_color_make(
            (uint8_t)std::min(255, (r * 22) / 100 + 8),
            (uint8_t)std::min(255, (g * 22) / 100 + 10),
            (uint8_t)std::min(255, (b * 22) / 100 + 14));
        return;
    }
    uint16_t hue = hue_for_id(cardId);
    outAccent = lv_color_hsv_to_rgb(hue, 70, 95);
    outBgTop  = lv_color_hsv_to_rgb(hue, 38, 16);
}

inline void format_duration(int seconds, char *buf, size_t len) {
    if (!buf || len == 0) return;
    if (seconds <= 0) {
        buf[0] = '\0';
        return;
    }
    int h = seconds / 3600;
    int m = (seconds % 3600) / 60;
    if (h > 0) snprintf(buf, len, "%dh %02dm", h, m);
    else       snprintf(buf, len, "%d min", m > 0 ? m : 1);
}

}  // namespace theme
