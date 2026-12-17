#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
EMU_DIR="$ROOT/tools/emu"
OUT_DIR="${1:-$EMU_DIR/build/screens}"

bash "$EMU_DIR/build.sh"
mkdir -p "$OUT_DIR"

SHOTS=(
  home
  grid
  detail
  player
  browse_series
  browse_authors
  settings
  auth_qr
  setup
  dev
)

TMP_DIR="$(mktemp -d)"
trap 'rm -rf "$TMP_DIR"' EXIT

for shot in "${SHOTS[@]}"; do
  "$EMU_DIR/build/yoto-emu" --shot "$shot" --out "$TMP_DIR/$shot.ppm"
done

python3 - "$TMP_DIR" "$OUT_DIR" "${SHOTS[@]}" <<'PYEOF'
import os, struct, sys, zlib

tmp_dir, out_dir, *shots = sys.argv[1:]

def ppm_to_png(ppm_path, png_path):
    with open(ppm_path, "rb") as f:
        magic = f.readline().strip()
        assert magic == b"P6", magic
        dims = f.readline().split()
        w, h = int(dims[0]), int(dims[1])
        maxv = int(f.readline().strip())
        assert maxv == 255, maxv
        rgb = f.read(w * h * 3)
        assert len(rgb) == w * h * 3

    stride = w * 3
    raw = bytearray()
    for y in range(h):
        raw.append(0)
        raw.extend(rgb[y * stride : (y + 1) * stride])

    def chunk(tag, data):
        return (
            struct.pack(">I", len(data))
            + tag
            + data
            + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)
        )

    ihdr = struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)
    idat = zlib.compress(bytes(raw), level=6)
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", idat) + chunk(b"IEND", b"")
    with open(png_path, "wb") as f:
        f.write(png)

for s in shots:
    ppm_to_png(os.path.join(tmp_dir, f"{s}.ppm"), os.path.join(out_dir, f"{s}.png"))
    print(f"Wrote {os.path.join(out_dir, s + '.png')}")
PYEOF
