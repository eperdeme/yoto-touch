# yoto-touch

A fully standalone kid-friendly touchscreen remote for the
[Yoto Player](https://yotoplay.com), built for the **Elecrow CrowPanel Advanced 9"
ESP32-P4 HMI (V1.2)**. Built for a 7-year-old with ~200 cards who needs a tidy
way to pick what to play without leaving cards strewn across her bedroom floor.

## Architecture

```
 ┌─────────────────────────────┐         HTTPS           ┌──────────────┐
 │ CrowPanel 9" ESP32-P4 V1.2  │ ◀─────────────────────▶ │  Yoto cloud  │
 │ ESP-IDF 5.5 + LVGL 9 (DSI)  │   OAuth2 device-flow    │ login.yoto.. │
 │ WiFi via onboard ESP32-C6   │   REST API              │ api.yoto..   │
 └─────────────────────────────┘                         └──────────────┘
```

No companion server needed — the ESP32-P4 talks directly to the Yoto API over
TLS (via the onboard ESP32-C6 over ESP-Hosted SDIO), handles OAuth2 device-code
auth with an on-screen QR code, caches the library manifest and RGB565 cover
thumbnails to microSD, keeps up to 240 covers hot in 32 MB PSRAM, and sends
play/pause/resume/stop/volume commands straight to any family Yoto Player.

Uses the official Yoto API documented at <https://yoto.dev/api/>:

- Device-flow auth: `POST https://login.yotoplay.com/oauth/device/code` + `/oauth/token`
- Library: `GET /card/family/library` for purchased/shared cards, fallback
  `GET /content/mine` for MYO cards, best-effort `GET /content/{cardId}` for
  MYO detail enrichment
- Devices: `GET /device-v2/devices/mine` (with multi-player switching)
- Commands: `POST /device-v2/{id}/command/card/start`, `card/pause`, `card/resume`,
  `card/stop`, `volume/set`

## Web Installer & USB Setup (No Toolchain Required)

You can flash the firmware and configure Wi-Fi + your Yoto Developer Client ID straight from desktop **Chrome** or **Edge** over Web Serial:

- **GitHub Pages:** `https://eperdeme.github.io/yoto-touch/` (auto-deployed from `main` by [`.github/workflows/pages.yml`](.github/workflows/pages.yml))
- **Local preview:** run `make web` (builds the ESP32-P4 binaries via Docker, renders the UI screenshots into `web/screens/`, and validates NVS safety) then `make serve-web` and open `http://localhost:8000`.
- Flashing uses the 4 explicit partition offsets (`0x2000`, `0x8000`, `0xf000`, `0x20000`), leaving NVS (`0x9000–0xEFFF`) untouched on updates so saved Wi-Fi credentials, Client ID, and OAuth tokens persist.

## Hardware

| Component | Details |
| --------- | ------- |
| Board | Elecrow CrowPanel Advanced 9" HMI V1.2 — ESP32-P4 (16 MB flash, 32 MB hex PSRAM @ 200 MHz) |
| Display | 1024×600 IPS EK79007 over MIPI-DSI (2 lanes @ 900 Mbps, 51 MHz DPI RGB565, DMA2D) |
| Touch | GT911 capacitive over I2C |
| Storage | microSD on SDMMC slot 0 (1-bit) |
| WiFi | Onboard ESP32-C6 co-processor over ESP-Hosted SDIO |

## Features

- **5×2 cover grid (10 cards/page)** — crisp 1:1 `160×160` RGB565 cover artwork with
  unobstructed 2-line titles below each cover, swipe left/right page turns, and
  slide-in animations
- **Alphabet quick-jump rail** — `A–Z` rail along the right edge to jump across large libraries
- **320×320 Card Detail "book page"** — per-card color theme, glowing 320×320 cover,
  series/duration/chapter chips, scrollable story description, and huge `PLAY` button
- **Series & Authors browser** — tabbed `Browse` modal to filter by series/author or launch
  individual books in a series
- **Multi-player & volume control** — switch between family Yoto players, slider + step
  volume control, inline pause/resume in the Now Playing pill
- **On-device OAuth QR pairing** — scan QR code with phone to sign in; persistent
  rotating refresh tokens in NVS
- **32 MB PSRAM LRU + SD cache** — up to 240 resident covers in PSRAM plus persistent
  `/sdcard/yoto/covers160/`, `/sdcard/yoto/covers320/`, `details/`, and `manifest.bin`
  for instant offline browsing on boot
- **Idle backlight management** — smooth PWM dim after 1 min, screen off after 5 min,
  wake touch swallowed safely so kids don't accidentally start playback
- **Hidden Developer & Settings panel** — 5 quick taps on the top-right status area for
  brightness slider, library refresh, sign-out, SD cache wipe, and live system telemetry

## Repo layout

| Path | What |
| ---- | ---- |
| `firmware/main/app_main.cpp` | Boot: NVS → display → touch → SD → app state → UI → net task |
| `firmware/main/app/` | `config.h`, `psram.h` (aligned64 + cache sync), `app_state.*` (NVS + LRU cache) |
| `firmware/main/board/` | EK79007 MIPI-DSI + LVGL port, GT911 wake-safe touch, SDMMC, ESP-Hosted WiFi |
| `firmware/main/net/` | `http_util.*` (PSRAM + keep-alive), `yoto_api.*`, Core-0 `net_task.*` |
| `firmware/main/storage/` | SD cache (`covers160/`, `covers320/`, `details/`, `manifest.bin`) |
| `firmware/main/ui/` | Modular 1024×600 LVGL 9 UI (`ui.cpp`, `ui_grid.cpp`, `ui_detail.cpp`, `ui_modals.cpp`) |
| `tools/emu/` | Headless LVGL 9 host emulator (`yoto-emu`) + ASan/UBSan unit & UI test suite |

## Quick start

### Prerequisites

- [ESP-IDF v5.5+](https://docs.espressif.com/projects/esp-idf/) with `esp32p4` support
  (or Docker with `espressif/idf:release-v5.5`)
- An Elecrow CrowPanel Advanced 9" HMI V1.2 (ESP32-P4)
- A Yoto API client ID from <https://dashboard.yoto.dev/> ("Public Client")
- A microSD card (FAT32)

### Build & flash

```bash
# Create secrets file (gitignored)
cp firmware/main/secrets.h.example firmware/main/secrets.h
# Edit firmware/main/secrets.h — fill in WIFI_SSID, WIFI_PASSWORD, YOTO_CLIENT_ID

# Build via local ESP-IDF:
make build
make fm PORT=/dev/cu.usbmodemXXXX

# Or build cleanly via Docker:
make docker-build

# Run host unit & UI tests (ASan/UBSan) and render 1024x600 screenshots:
make test
make screens
```
