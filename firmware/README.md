# Firmware

Two targets live here during the hardware migration:

- **`main/` + `components/` (ACTIVE)** — ESP-IDF 5.5 port for the
  **CrowPanel Advanced 9" ESP32-P4** (1024×600 MIPI-DSI, GT911, WiFi via
  onboard ESP32-C6 over ESP-Hosted SDIO). This is where new work happens.
- **`arduino/` (LEGACY, reference only)** — PlatformIO/Arduino firmware for the
  CrowPanel 7" ESP32-S3. Kept until the P4 port reaches feature parity, then deleted.

## ESP32-P4 port (ESP-IDF)

### Source layout

| Path | Role |
| ---- | ---- |
| `main/app_main.cpp` | Boot: NVS → display → touch → SD → boot UI → net task |
| `main/board/` | Board bring-up: EK79007 DSI display + LVGL port, GT911 touch, SDMMC, WiFi (esp_wifi_remote/ESP-Hosted), backlight |
| `main/net/yoto_api.*` | Yoto REST client — OAuth device flow, rotating-refresh-token state machine, library, covers (240px), player commands |
| `main/net/http_util.*` | esp_http_client wrappers with esp_crt_bundle TLS |
| `main/net/net_task.*` | Core-0 network task: WiFi → SNTP → auth → library → cover smoke test |
| `main/storage/sd_cache.*` | SD cache: RGB565 covers (`/sdcard/yoto/covers240/`), detail sidecars, manifest v8 |
| `main/ui/ui_boot.*` | Bring-up status/pairing screen (full UI lands next phase) |
| `main/app/` | `config.h` (THUMB_SIZE=240), PSRAM allocator helpers |
| `components/arduinojson`, `components/pngle` | Vendored single-header ArduinoJson v7 + pngle streaming PNG decoder |
| `partitions.csv` | 16 MB flash: 2× 6 MB OTA slots |
| `sdkconfig.defaults` | P4 + 32MB hex PSRAM @200MHz + ESP-Hosted C6 SDIO pins + LVGL fonts |

### Build & flash

Requires [ESP-IDF v5.5+](https://docs.espressif.com/projects/esp-idf/) installed
at `~/esp/esp-idf` with the `esp32p4` toolchain (`./install.sh esp32p4`).

```bash
# Create your secrets file (gitignored)
cat > firmware/main/secrets.h <<'EOF'
#pragma once
#define WIFI_SSID     "your-ssid"
#define WIFI_PASSWORD "your-password"
#define YOTO_CLIENT_ID "your-client-id"   // https://dashboard.yoto.dev/
EOF

# From repo root (wraps idf.py):
make build          # build
make fm             # flash + monitor  (override PORT=/dev/cu.usbmodemXXXX)

# Or directly:
cd firmware && . ~/esp/esp-idf/export.sh && idf.py build flash monitor
```

### Memory budget

| Resource | Budget |
| -------- | ------ |
| Flash | 6 MB per OTA slot, firmware ~1.6 MB (74% free) |
| PSRAM | 32 MB hex @200MHz — 2× full framebuffers (~2.4 MB), LVGL, covers, JSON |
| SD card | Covers: 112.5 KB each (240×240 RGB565). Manifest + detail sidecars |

---

## Legacy: CrowPanel 7" (ESP32-S3 / 800×480 / GT911)

Arduino + LVGL 9 standalone firmware for the kid-facing card picker.
Talks directly to the Yoto API — no companion server required.

## Source files

| File | Role |
| ---- | ---- |
| `arduino/src/main.cpp` | Boot flow, LVGL UI, net task, grid rendering, card detail |
| `arduino/src/yoto_api.cpp` | Yoto REST client — OAuth, library, covers, player commands |
| `arduino/src/yoto_api.h` | API function and struct declarations |
| `arduino/src/sd_cache.cpp` | SD card cache — RGB565 covers + binary manifest |
| `arduino/src/sd_cache.h` | Cache interface and `CardMeta` struct |
| `arduino/src/lv_mem_psram.cpp` | Custom LVGL allocator routing to PSRAM |
| `arduino/src/secrets.h.example` | Template — WiFi creds + Yoto client ID |
| `arduino/include/pins.h` | CrowPanel 7" pin map (RGB panel, GT911, SD, backlight) |
| `arduino/include/lv_conf.h` | LVGL 9 configuration (RGB565, PSRAM allocator, fonts) |
| `arduino/platformio.ini` | PlatformIO build config |

## Toolchain

- **PlatformIO** with [pioarduino](https://github.com/pioarduino/platform-espressif32)
  fork (Arduino-ESP32 v3 / IDF v5)
- **LVGL 9.5.0** — direct render mode into the RGB panel framebuffer
- **Arduino_GFX 1.6.5** — ESP32-S3 RGB parallel panel with bounce buffer DMA
- **SdFat 2.2.3** — FAT32/exFAT on HSPI with RAII mutex for thread safety
- **pngle 1.1.0** — streaming PNG decode for cover thumbnails
- **TJpg_Decoder 1.1.0** — JPEG decode fallback
- **ElegantOTA 3.1.7** — web-based firmware updates

## Build & flash

```bash
cd firmware/arduino

# Create your secrets file
cp src/secrets.h.example src/secrets.h
# Edit: set WIFI_SSID, WIFI_PASSWORD, YOTO_CLIENT_ID

# Build and upload (serial via CH343 USB-UART)
pio run -t upload

# Monitor
pio device monitor -b 115200
```

## Memory budget

| Resource | Budget |
| -------- | ------ |
| Flash | 1.875 MB per OTA slot (`min_spiffs.csv`), firmware ~90% |
| PSRAM | 8 MB octal — framebuffer (~750 KB), LVGL heap, cover cache |
| Internal DRAM | ~190 KB free — WiFi/BT stack, FreeRTOS, SPI DMA |
| SD card | Covers: 41 KB each (144×144 RGB565). Manifest: ~10–50 KB |

## Architecture notes

- **Dual-core**: LVGL UI on core 1 (Arduino loop), all HTTP/TLS on core 0
  (FreeRTOS task, 16 KB stack, priority 2)
- **Cover pipeline**: CDN URL + `?width=144&quality=70` → PNG download →
  pngle streaming decode → contain/letterbox RGB565 conversion → SD cache
- **SD SPI mutex**: RAII `SdLock` struct prevents SPI bus contention between cores
- **WiFi power-save disabled**: `esp_wifi_set_ps(WIFI_PS_NONE)` prevents PHY
  timer allocation failures during TLS handshakes
- **Cover eviction**: only current page ± 1 kept in PSRAM; distant covers
  freed and reloaded from SD on demand
