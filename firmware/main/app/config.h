#pragma once
// App-wide configuration constants.

// Cover thumbnails: 240x240 RGB565 (115,200 bytes — a multiple of 64 for
// cache-line-aligned esp_cache_msync). Bumped from 144 on the S3 board; the
// SD cache directory is versioned so old caches are simply re-downloaded.
#define THUMB_SIZE   240
#define THUMB_BYTES  (THUMB_SIZE * THUMB_SIZE * 2)

// Detail-view cover size.
#define DETAIL_COVER_SIZE 400
