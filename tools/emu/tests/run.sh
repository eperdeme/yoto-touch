#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
EMU_DIR="$ROOT/tools/emu"

export EMU_SANITIZE=1
export EMU_BUILD_TESTS=1
export EMU_BUILD_CLI=1
bash "$EMU_DIR/build.sh"

export ASAN_OPTIONS="${ASAN_OPTIONS:-detect_leaks=1:abort_on_error=1}"
export UBSAN_OPTIONS="${UBSAN_OPTIONS:-print_stacktrace=1:halt_on_error=1}"

echo "=== Running host unit & UI tests (ASan + UBSan) ==="
"$EMU_DIR/build/test_device_config"
"$EMU_DIR/build/test_sd_cache"
"$EMU_DIR/build/test_app_state"
"$EMU_DIR/build/test_yoto_api"
"$EMU_DIR/build/test_ota"
YOTO_REAL_FIXTURES="${YOTO_REAL_FIXTURES:-$EMU_DIR/fixtures/real}" "$EMU_DIR/build/test_real_fixtures"
"$EMU_DIR/build/test_ui"

echo "=== Smoke-testing headless --shot renders ==="
TMP_SHOT_DIR="$(mktemp -d)"
trap 'rm -rf "$TMP_SHOT_DIR"' EXIT
"$EMU_DIR/build/yoto-emu" --shot grid --out "$TMP_SHOT_DIR/grid.ppm"
"$EMU_DIR/build/yoto-emu" --shot auth_qr --out "$TMP_SHOT_DIR/auth_qr.ppm"
test -s "$TMP_SHOT_DIR/grid.ppm"
test -s "$TMP_SHOT_DIR/auth_qr.ppm"

echo "=== All host tests passed ==="
