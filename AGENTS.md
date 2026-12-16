# Project Guidelines

## Architecture

Standalone ESP32-P4 firmware (no companion server). The device talks directly
to the Yoto cloud API over TLS from the ESP32-P4 (via the onboard ESP32-C6
co-processor over ESP-Hosted SDIO).

**Target: Elecrow CrowPanel Advanced 9" HMI V1.2 (ESP32-P4, ESP-IDF 5.5+ in `firmware/main/`).**

- **Dual-core split**: LVGL UI task on core 1 (`esp_lvgl_port`), all network I/O
  on core 0 via a FreeRTOS task (`net/net_task.cpp`).
- **Cover pipeline**: Yoto CDN URL → append `?width=N&quality=85` → HTTPS GET
  (`esp_http_client` + `esp_crt_bundle`, keep-alive) with redirect following →
  PNG decode via `pngle` into 64-byte aligned PSRAM → dark-card letterbox RGB565
  conversion + `esp_cache_msync` → SD cache save → LVGL `lv_image_dsc_t` display.
  Grid uses `160×160` (`5×2` grid, 1:1 native); detail view uses `320×320`.
- **SD cache**: covers as raw RGB565 files (`/sdcard/yoto/covers160/` and
  `/sdcard/yoto/covers320/`), manifest as binary (v8), card-detail JSON
  sidecars. All SD access protected by `SdLock` RAII mutex.

## Hardware

- **Board**: Elecrow CrowPanel Advanced 9" HMI V1.2 — ESP32-P4 (16 MB flash,
  32 MB hex PSRAM @ 200 MHz)
- **Display**: 1024×600 EK79007 MIPI-DSI (2 lanes @ 900 Mbps, DPI 51 MHz RGB565);
  needs LDO ch3=2500mV + ch4=3300mV before DSI init; `esp_lvgl_port` double-buffered
  in PSRAM with `swap_bytes = false`
- **Touch**: GT911 on I2C (SDA=45, SCL=46, RST=40, INT=42; addr 0x5D then 0x14)
- **SD card**: SDMMC slot 0, 1-bit (CLK=43, CMD=44, D0=39)
- **Backlight**: GPIO 31, LEDC 30 kHz 11-bit, duty = brightness×18+200
- **WiFi**: onboard ESP32-C6 over ESP-Hosted SDIO (`esp_wifi_remote` — standard
  `esp_wifi` API works); slot 1 4-bit CMD=19 CLK=18 D0=17 D1=16 D2=15 D3=14, reset=32

## Build and Test

```bash
# From repo root (wraps idf.py; requires ESP-IDF 5.5+ at ~/esp/esp-idf):
make build
make fm PORT=/dev/cu.usbmodemXXXX   # flash + monitor

# Or using Docker (espressif/idf:release-v5.5):
make docker-build

# Host emulator unit/UI tests (ASan/UBSan) and 1024x600 screenshot renders:
make test
make screens
```

- ESP-IDF v5.5+, target `esp32p4`, managed components in `main/idf_component.yml`
- Partition: `partitions.csv` — two 6 MB OTA app slots
- C++17 (`gnu++17`, `-fno-exceptions`); secrets in `firmware/main/secrets.h` (gitignored)
- Host test suite (`tools/emu/tests/run.sh`) validates OAuth/API state machine, SD cache, LRU eviction, and LVGL 9 UI interactions under ASan/UBSan; also verify `esp32p4` compilation with `idf.py build` / `make docker-build` and runtime on hardware

## Conventions

### Memory

- Large allocations (covers, card lists, JSON bodies) use PSRAM via
  `app/psram.h` (`PsramVector`, `PsramString`, `psram_alloc_aligned64`).
- Cover pixel buffers (`160×160×2 = 51,200` B, `320×320×2 = 204,800` B) are
  64-byte cache-line aligned and synced with `psram_sync_c2m()` (`esp_cache_msync`).
- Up to 240 grid covers stay resident in PSRAM LRU cache (`app/app_state.cpp`);
  eviction only runs on the UI thread (Core 1) after detaching LVGL image widgets
  and calling `lv_image_cache_drop()`.
- SDMMC DMA transfers use a 4 KB internal-DRAM bounce buffer (`readBounced`/`writeBounced`
  in `storage/sd_cache.cpp`).

### Thread safety

- `cover_cache_lock()` / `cover_cache_unlock()` protects the LRU `coverCache` map
  across cores.
- `s_sdMtx` protects all SD card access (RAII `SdLock` in `storage/sd_cache.cpp`).
- `netTask` (Core 0) must NEVER touch LVGL objects. It writes to mutex-protected
  mailboxes in `net/net_task.cpp`, and the 30 ms LVGL timer in `ui/ui.cpp`
  consumes results on Core 1.

### Yoto API

- **Before making any changes to API calls, always check the official docs at
  <https://yoto.dev/api/> first.** The API has undocumented quirks (e.g. CDN
  query params, content-type behaviour, scope requirements) that aren't
  obvious from reading the code alone. Fetch the relevant endpoint docs to
  confirm request/response shape, required scopes, and error codes.
- Auth: `login.yotoplay.com`. API: `api.yotoplay.com`.
- Yoto dev portal is the source of truth for OAuth scopes. Only these portal
  scopes are defined: `family:library:view`, `family:library:manage`,
  `user:content:view`, `user:icons:manage`, `user:content:manage`,
  `family:devices:view`, `family:devices:manage`, `family:devices:control`,
  `family:view`, `offline_access`. If endpoint docs imply a scope outside this
  list, ask the user to revalidate it against the Yoto dev portal before using it.
- Current requested scopes: `offline_access family:library:view family:devices:view family:devices:control user:content:view`
- Tokens stored in NVS namespace `"yoto_auth"`; UI state in `"yoto_ui"`.
- WiFi power-save disabled (`esp_wifi_set_ps(WIFI_PS_NONE)`) after IP assignment.
- CDN supports `?width=N&height=N&quality=N` (not shorthand `?w=` or `?q=`).
  CDN returns PNG regardless of source format.

### LVGL

- LVGL 9 (`lvgl/lvgl: ^9.2.0` via `espressif/esp_lvgl_port: ^2.6.0`).
- Enabled Montserrat fonts: 12, 14, 16, 18, 20, 24, 28, 32, 40, 48.
- Image descriptors (`lv_image_dsc_t`) use `LV_COLOR_FORMAT_RGB565`,
  stride = width × 2 bytes, data in little-endian byte order.
- `CONFIG_LV_USE_QRCODE=y` for auth QR code display.

### Code style

- Modular UI split across `ui/ui.cpp`, `ui/ui_grid.cpp`, `ui/ui_detail.cpp`,
  `ui/ui_modals.cpp`, and `ui/ui_theme.h`.
- API client in `net/yoto_api.cpp` — all functions are blocking, call from `netTask` only.
- Use `ESP_LOGI` / `ESP_LOGW` / `ESP_LOGE` with component `TAG` prefixes.
