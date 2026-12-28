#pragma once
// App-wide configuration constants for CrowPanel Advanced 9" (1024x600).

#define YOTO_TOUCH_VERSION             "2.2.0"
#define YOTO_WEB_INSTALLER_URL         "https://eperdeme.github.io/yoto-touch/"
#define YOTO_OTA_MANIFEST_URL          YOTO_WEB_INSTALLER_URL "stable/manifest.json"
#define YOTO_OTA_UNSTABLE_MANIFEST_URL YOTO_WEB_INSTALLER_URL "unstable/manifest.json"

// Grid layout: 5x2 = 10 cards per page.
#define GRID_COLS 5
#define GRID_ROWS 2
#define PAGE_SIZE (GRID_COLS * GRID_ROWS)

// Grid cover thumbnails: 160x160 RGB565 (51,200 bytes = 800 * 64, exact
// cache-line multiple). Rendered 1:1 in the 5x2 grid with zero scaling.
#define THUMB_SIZE  160
#define THUMB_BYTES (THUMB_SIZE * THUMB_SIZE * 2)

// Detail-view cover size: 320x320 RGB565 (204,800 bytes = 3200 * 64).
#define DETAIL_COVER_SIZE  320
#define DETAIL_COVER_BYTES (DETAIL_COVER_SIZE * DETAIL_COVER_SIZE * 2)

// Up to 240 resident 160x160 covers in 32MB PSRAM (~12.3 MB). Keeps an entire
// ~200-card family library hot in RAM for instant page turns.
#define COVER_CACHE_MAX_RESIDENT 240

// Recent plays and pinned favorites tracked in NVS.
#define RECENT_HISTORY_LIMIT 48
#define FAVORITES_LIMIT      12

// Delay before confirming a freshly booted OTA image as valid (cancels rollback).
#define OTA_CONFIRM_DELAY_MS (20ULL * 1000ULL)

// Idle backlight management.
#define IDLE_DIM_MS       (60ULL * 1000ULL)
#define IDLE_OFF_MS       (5ULL * 60ULL * 1000ULL)
#define BL_ACTIVE_DEFAULT 85
#define BL_DIM_PERCENT    12
