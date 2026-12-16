# Firmware

ESP-IDF 5.5+ firmware for the **Elecrow CrowPanel Advanced 9" ESP32-P4 (V1.2)**
(1024×600 EK79007 MIPI-DSI, GT911 capacitive touch, SDMMC microSD, WiFi via
onboard ESP32-C6 over ESP-Hosted SDIO).

## Source layout

| Path | Role |
| ---- | ---- |
| `main/app_main.cpp` | Boot: NVS → display → touch → SD → app state → UI → net task |
| `main/app/config.h` | Layout & cache constants (`5×2` grid, `160px` thumbs, `320px` detail, `240` LRU cap) |
| `main/app/psram.h` | PSRAM STL allocator + 64-byte cache-line-aligned alloc & `esp_cache_msync` helpers |
| `main/app/app_state.*` | NVS UI state, recent history, filter/sort engine, thread-safe 240-entry LRU cover cache |
| `main/board/` | EK79007 DSI display + LVGL port, GT911 wake-safe touch, SDMMC (20→10 MHz), ESP-Hosted WiFi |
| `main/net/http_util.*` | `esp_http_client` with PSRAM body sink, `esp_crt_bundle` TLS, keep-alive CDN downloads |
| `main/net/yoto_api.*` | Yoto REST client — OAuth device flow, rotating refresh tokens, library, 160/320px covers, player control |
| `main/net/net_task.*` | Core-0 network task: WiFi/SNTP/auth/sync + FreeRTOS queue & Core-1 UI mailboxes |
| `main/storage/sd_cache.*` | SD cache: `/sdcard/yoto/covers160/`, `/sdcard/yoto/covers320/`, `details/`, `manifest.bin` (v8) |
| `main/ui/` | 1024×600 LVGL 9 UI: `ui.cpp`, `ui_grid.cpp`, `ui_detail.cpp`, `ui_modals.cpp`, `ui_theme.h` |
| `components/` | Vendored ArduinoJson v7 and pngle streaming PNG decoder |
| `partitions.csv` | 16 MB flash: 2× 6 MB OTA app slots + NVS |
| `sdkconfig.defaults` | ESP32-P4 + 32 MB hex PSRAM @ 200 MHz + ESP-Hosted C6 SDIO pins + LVGL 9 config |

## Build & flash

Requires [ESP-IDF v5.5+](https://docs.espressif.com/projects/esp-idf/) installed
at `~/esp/esp-idf` with the `esp32p4` toolchain (`./install.sh esp32p4`), or
Docker (`espressif/idf:release-v5.5`).

```bash
# Create your secrets file (gitignored)
cp firmware/main/secrets.h.example firmware/main/secrets.h
# Edit WIFI_SSID, WIFI_PASSWORD, YOTO_CLIENT_ID

# Build via local ESP-IDF:
make build
make fm             # flash + monitor (override PORT=/dev/cu.usbmodemXXXX)

# Or build via Docker:
make docker-build
```

## Memory budget

| Resource | Budget |
| -------- | ------ |
| Flash | 6 MB per OTA slot (`partitions.csv`) |
| PSRAM | 32 MB hex @ 200 MHz — 2× full 1024×600 framebuffers (~2.4 MB), 240-entry 160px LRU cover cache (~12.3 MB), LVGL/JSON |
| SD card | Grid covers: 50 KB each (`160×160` RGB565). Detail covers: 200 KB each (`320×320` RGB565). Manifest + detail sidecars |
