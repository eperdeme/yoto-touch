#pragma once
// Design tokens, live multi-theme palettes, and pure helpers for 1024x600 UI.

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include "lvgl.h"

namespace theme {

// Legacy Midnight constants (kept as defaults / fixed semantic colors)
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

enum ThemeId {
    kThemeMidnight  = 0,
    kThemeAutumn    = 1,
    kThemeChristmas = 2,
    kThemeBedtime   = 3,
    kThemeForest    = 4,
    kThemeDaylight  = 5,
    kThemeCount     = 6,
};

struct ThemePalette {
    const char *name;
    uint32_t bgCanvas;
    uint32_t bgBar;
    uint32_t bgCard;
    uint32_t bgElevated;
    uint32_t borderMuted;
    uint32_t textPrimary;
    uint32_t textMuted;
    uint32_t textDim;
    uint32_t accentPrimary;
    uint32_t accentSecondary;
    uint32_t accentPlay;
    bool isLight;
};

inline const ThemePalette &palette(int id) {
    static constexpr ThemePalette kPalettes[kThemeCount] = {
        { "Midnight",  0x0B1018, 0x131B26, 0x1A2332, 0x222D3F, 0x2D3A4F,
          0xF0F4F8, 0x8B9AB0, 0x5C6B80, 0x3B82F6, 0x8B5CF6, 0x22C55E, false },
        { "Autumn",    0x0C0907, 0x16110D, 0x211913, 0x2E2219, 0x453224,
          0xFFF7ED, 0xC9A88C, 0x7A5E48, 0xF97316, 0xD97706, 0x22C55E, false },
        { "Christmas", 0x08130E, 0x0F2018, 0x162E22, 0x1F3E2F, 0x2F5944,
          0xF8FAF5, 0xA3C4B0, 0x5F826E, 0xDC2626, 0xEAB308, 0x22C55E, false },
        { "Bedtime",   0x110D0A, 0x1A1410, 0x241C16, 0x30261E, 0x46382C,
          0xF5E6D3, 0xB39A82, 0x6E5B4B, 0xD97706, 0xB45309, 0x16A34A, false },
        { "Forest",    0x091210, 0x101E1A, 0x172A24, 0x203830, 0x2F4F44,
          0xECFDF5, 0x8FB8A8, 0x537568, 0x10B981, 0x14B8A6, 0x22C55E, false },
        { "Daylight",  0xEFF3F8, 0xFFFFFF, 0xFFFFFF, 0xE2E8F0, 0xCBD5E1,
          0x0F172A, 0x475569, 0x94A3B8, 0x2563EB, 0x7C3AED, 0x16A34A, true },
    };
    if (id < 0 || id >= kThemeCount) id = kThemeMidnight;
    return kPalettes[id];
}

inline int &active_theme_slot() {
    static int s_themeId = kThemeMidnight;
    return s_themeId;
}

inline void set_theme(int id) {
    if (id < 0 || id >= kThemeCount) id = kThemeMidnight;
    active_theme_slot() = id;
}

inline int current_id() {
    return active_theme_slot();
}

inline const ThemePalette &current() {
    return palette(active_theme_slot());
}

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
    bool isLight = current().isLight;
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
        if (isLight) {
            outBgTop = lv_color_make(
                (uint8_t)(255 - ((255 - r) * 14) / 100),
                (uint8_t)(255 - ((255 - g) * 14) / 100),
                (uint8_t)(255 - ((255 - b) * 14) / 100));
        } else {
            outBgTop = lv_color_make(
                (uint8_t)std::min(255, (r * 22) / 100 + 8),
                (uint8_t)std::min(255, (g * 22) / 100 + 10),
                (uint8_t)std::min(255, (b * 22) / 100 + 14));
        }
        return;
    }
    uint16_t hue = hue_for_id(cardId);
    outAccent = lv_color_hsv_to_rgb(hue, 70, 95);
    outBgTop  = isLight ? lv_color_hsv_to_rgb(hue, 12, 95)
                        : lv_color_hsv_to_rgb(hue, 38, 16);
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
