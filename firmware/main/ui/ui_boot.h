#pragma once
// Minimal bring-up UI: full-screen status page that shows boot progress, the
// OAuth device-code during pairing, and a test cover once the pipeline works.
// All functions are thread-safe (lock LVGL internally).

#include <cstdint>

void ui_init();

// printf-style status line.
void ui_set_status(const char *fmt, ...);

// Show / hide the pairing panel with the user code + verification URL.
void ui_show_auth(const char *userCode, const char *verificationUri);
void ui_hide_auth();

// Display a decoded RGB565 cover (size x size) to prove the pipeline.
// Takes ownership snapshot: copies into an internal buffer.
void ui_show_test_cover(const uint8_t *rgb565, int size);
