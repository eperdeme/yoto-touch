# Project Guidelines

## Architecture

Standalone ESP32 firmware (no companion server). The device talks directly
to the Yoto cloud API over TLS from the ESP32.

**ACTIVE target: ESP32-P4 ESP-IDF port in `firmware/main/`.** The legacy
ESP32-S3 Arduino firmware in `firmware/arduino/` is reference-only until the
P4 port reaches feature parity, then it gets deleted.

- **Dual-core split**: LVGL UI task on core 1 (esp_lvgl_port), all network I/O
  on core 0 via a FreeRTOS task (`net_task.cpp`).
- **Cover pipeline**: Yoto CDN URL → append `?width=240&quality=85` → HTTPS GET
  (esp_http_client + esp_crt_bundle) with redirect following → PNG decode via
  pngle → contain/letterbox RGB565 conversion → SD cache save → LVGL
  `lv_image_dsc_t` display.
- **SD cache**: covers as raw RGB565 files (`/sdcard/yoto/covers240/`),
  manifest as binary (v8), card-detail JSON sidecars. All SD access protected
  by `SdLock` RAII mutex.

## Hardware

- **Board**: Elecrow CrowPanel Advanced 9" HMI V1.2 — ESP32-P4 (16 MB flash,
  32 MB hex PSRAM @200MHz)
- **Display**: 1024×600 EK79007 MIPI-DSI (2 lanes @900Mbps, DPI 51MHz RGB565);
  needs LDO ch3=2500mV + ch4=3300mV before DSI init
- **Touch**: GT911 on I2C (SDA=45, SCL=46, RST=40, INT=42; addr 0x5D then 0x14)
- **SD card**: SDMMC slot 0, 1-bit (CLK=43, CMD=44, D0=39)
- **Backlight**: GPIO 31, LEDC 30kHz 11-bit, duty = brightness×18+200
- **WiFi**: onboard ESP32-C6 over ESP-Hosted SDIO (esp_wifi_remote — standard
  esp_wifi API works); slot 1 CMD=19 CLK=18 D0=14 D1=15, reset=32

## Build and Test

```bash
# From repo root (wraps idf.py; requires ESP-IDF 5.5+ at ~/esp/esp-idf):
make build
make fm PORT=/dev/cu.usbmodemXXXX   # flash + monitor

# Or directly:
cd firmware && . ~/esp/esp-idf/export.sh && idf.py build flash monitor
```

- ESP-IDF v5.5+, target `esp32p4`, managed components in `main/idf_component.yml`
- Partition: `partitions.csv` — two 6 MB OTA app slots
- C++17 (`gnu++17`); secrets in `firmware/main/secrets.h` (gitignored)
- No unit tests — verify by flashing and monitoring serial output

## Conventions

### Memory

- All LVGL allocations go through the custom PSRAM allocator (`lv_mem_psram.cpp`).
  Never use `lv_malloc` for non-LVGL buffers; use `ps_malloc` for large PSRAM
  allocations and stack/heap for small internal-DRAM buffers.
- ESP32 SPI DMA cannot read from PSRAM. SD card reads/writes use a 4 KB
  internal-DRAM bounce buffer (`readBounced`/`writeBounced` in `sd_cache.cpp`).
- Cover buffers are 144×144×2 = 41,472 bytes each in PSRAM. Only current
  page ± 1 page kept resident; distant pages evicted and reloaded from SD.

### Thread safety

- `coverCacheMtx` protects the `coverCache` map (read/write from both cores).
- `s_sdMtx` protects all SD card SPI access (RAII `SdLock` in `sd_cache.cpp`).
- Net task must never touch LVGL objects. It writes to shared buffers under
  mutex, sets volatile flags, and the UI loop picks up results.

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
- Tokens stored in NVS namespace `"yoto_auth"`.
- Per-request `WiFiClientSecure` (no persistent TLS session).
- WiFi power-save disabled (`esp_wifi_set_ps(WIFI_PS_NONE)`) to prevent
  PHY timer crashes during TLS handshakes.
- CDN supports `?width=N&height=N&quality=N` (not shorthand `?w=` or `?q=`).
  CDN returns PNG regardless of source format.

### LVGL

- LVGL 9.5.0 with `LV_DISPLAY_RENDER_MODE_DIRECT`.
- Available fonts: Montserrat 12, 14, 16, 20, 24 only.
- Image descriptors (`lv_image_dsc_t`) use `LV_COLOR_FORMAT_RGB565`,
  stride = width × 2 bytes, data in little-endian byte order.
- `LV_USE_LODEPNG 1` enables bundled lodepng for PNG decode.
- `LV_USE_QRCODE 1` for auth QR code display.

### Code style

- Single-file UI in `main.cpp` (large but keeps all LVGL widget code together).
- API client in `yoto_api.cpp` — all functions are blocking, call from net task only.
- Prefer `Serial.printf` for debug logging with `[tag]` prefixes
  (e.g. `[yoto]`, `[cover]`, `[sd]`, `[net]`).
- Use `ps_malloc` / `free` for PSRAM, `new` / `delete` for small structs.
