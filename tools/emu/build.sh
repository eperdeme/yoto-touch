#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
EMU_DIR="$ROOT/tools/emu"
MAIN_DIR="$ROOT/firmware/main"
COMP_DIR="$ROOT/firmware/components"
LVGL_DIR="${LVGL_DIR:-$EMU_DIR/.cache/lvgl}"

if [ ! -d "$LVGL_DIR/src" ]; then
  echo "[emu] Fetching LVGL v9.6.1 into $LVGL_DIR ..."
  mkdir -p "$(dirname "$LVGL_DIR")"
  git clone --depth 1 --branch v9.6.1 https://github.com/lvgl/lvgl.git "$LVGL_DIR"
fi

SANITIZE="${EMU_SANITIZE:-0}"
FLAVOR="rel"
SAN_FLAGS=""
if [ "$SANITIZE" = "1" ]; then
  FLAVOR="asan"
  SAN_FLAGS="-fsanitize=address,undefined -fno-omit-frame-pointer"
fi

BUILD_DIR="$EMU_DIR/build/$FLAVOR"
mkdir -p "$BUILD_DIR/lvgl_obj" "$EMU_DIR/build"

CFLAGS_COMMON="-O2 -g -Wall -Wextra -DLV_CONF_INCLUDE_SIMPLE -I$EMU_DIR -I$LVGL_DIR $SAN_FLAGS"
CXXFLAGS_COMMON="-std=gnu++17 -O2 -g -fno-exceptions -Wall -Wextra -DLV_CONF_INCLUDE_SIMPLE -I$EMU_DIR/shims -I$MAIN_DIR -I$EMU_DIR -I$LVGL_DIR -I$COMP_DIR/arduinojson/include -I$COMP_DIR/pngle $SAN_FLAGS"
LDFLAGS_COMMON="$SAN_FLAGS -lpthread"

# Build & cache liblvgl.a
LVGL_LIB="$BUILD_DIR/liblvgl.a"
if [ ! -f "$LVGL_LIB" ] || [ "$EMU_DIR/lv_conf.h" -nt "$LVGL_LIB" ]; then
  echo "[emu] Building liblvgl.a ($FLAVOR)..."
  mapfile -t LVGL_SRCS < <(find "$LVGL_DIR/src" -name '*.c' \
    ! -path '*/draw/nxp/*' ! -path '*/draw/renesas/*' ! -path '*/draw/vg_lite/*' \
    ! -path '*/draw/sdl/*' ! -path '*/draw/opengles/*' ! -path '*/draw/espressif/*' \
    ! -path '*/drivers/*' | sort)
  NPROC="$(nproc 2>/dev/null || echo 4)"
  printf '%s\0' "${LVGL_SRCS[@]}" | xargs -0 -P "$NPROC" -I {} bash -c '
    src="$1"
    rel="${src#'"$LVGL_DIR"'/}"
    obj="'"$BUILD_DIR"'/lvgl_obj/${rel//\//_}.o"
    gcc '"$CFLAGS_COMMON"' -c "$src" -o "$obj"
  ' _ {}
  ar rcs "$LVGL_LIB" "$BUILD_DIR"/lvgl_obj/*.o
fi

# Compile pngle + miniz C objects
PNGLE_OBJ="$BUILD_DIR/pngle.o"
MINIZ_OBJ="$BUILD_DIR/miniz.o"
if [ ! -f "$PNGLE_OBJ" ] || [ "$COMP_DIR/pngle/pngle.c" -nt "$PNGLE_OBJ" ]; then
  gcc -O2 -g -I"$COMP_DIR/pngle" $SAN_FLAGS -c "$COMP_DIR/pngle/pngle.c" -o "$PNGLE_OBJ"
fi
if [ ! -f "$MINIZ_OBJ" ] || [ "$COMP_DIR/pngle/miniz.c" -nt "$MINIZ_OBJ" ]; then
  gcc -O2 -g -I"$COMP_DIR/pngle" $SAN_FLAGS -c "$COMP_DIR/pngle/miniz.c" -o "$MINIZ_OBJ"
fi

# Core host + firmware C++ sources
EMU_SRCS=(
  "$EMU_DIR/host_runtime.cpp"
  "$EMU_DIR/host_board.cpp"
  "$EMU_DIR/host_http.cpp"
  "$EMU_DIR/host_ota.cpp"
  "$EMU_DIR/fixtures.cpp"
  "$MAIN_DIR/app/app_state.cpp"
  "$MAIN_DIR/app/device_config.cpp"
  "$MAIN_DIR/storage/sd_cache.cpp"
  "$MAIN_DIR/net/yoto_api.cpp"
  "$MAIN_DIR/net/ota_update.cpp"
  "$MAIN_DIR/net/net_task.cpp"
  "$MAIN_DIR/ui/ui.cpp"
  "$MAIN_DIR/ui/ui_grid.cpp"
  "$MAIN_DIR/ui/ui_home.cpp"
  "$MAIN_DIR/ui/ui_library.cpp"
  "$MAIN_DIR/ui/ui_browse.cpp"
  "$MAIN_DIR/ui/ui_detail.cpp"
  "$MAIN_DIR/ui/ui_modals.cpp"
)

EMU_OBJS=("$PNGLE_OBJ" "$MINIZ_OBJ")
for src in "${EMU_SRCS[@]}"; do
  base="$(basename "${src%.cpp}").o"
  obj="$BUILD_DIR/$base"
  if [ ! -f "$obj" ] || [ "$src" -nt "$obj" ]; then
    g++ $CXXFLAGS_COMMON -c "$src" -o "$obj"
  fi
  EMU_OBJS+=("$obj")
done

if [ "${EMU_BUILD_CLI:-1}" = "1" ]; then
  echo "[emu] Linking yoto-emu ($FLAVOR)..."
  g++ $CXXFLAGS_COMMON "$EMU_DIR/main_emu.cpp" "${EMU_OBJS[@]}" "$LVGL_LIB" $LDFLAGS_COMMON -o "$EMU_DIR/build/yoto-emu"
fi

if [ "${EMU_BUILD_TESTS:-0}" = "1" ]; then
  for tsrc in "$EMU_DIR"/tests/test_*.cpp; do
    tname="$(basename "${tsrc%.cpp}")"
    echo "[emu] Linking $tname ($FLAVOR)..."
    g++ $CXXFLAGS_COMMON -I"$EMU_DIR/tests" "$tsrc" "${EMU_OBJS[@]}" "$LVGL_LIB" $LDFLAGS_COMMON -o "$EMU_DIR/build/$tname"
  done
fi
