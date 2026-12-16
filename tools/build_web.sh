#!/usr/bin/env bash
# Build firmware binaries + rendered UI screenshots + cache-busted web/ installer bundle.
# Usage:
#   bash tools/build_web.sh
#   SKIP_FIRMWARE_BUILD=1 bash tools/build_web.sh   # reuse existing firmware/build/
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

if [ "${SKIP_FIRMWARE_BUILD:-0}" != "1" ]; then
  if command -v idf.py >/dev/null 2>&1; then
    (cd firmware && idf.py set-target esp32p4 && idf.py build)
  else
    make docker-build
  fi
fi

mkdir -p web/firmware
cp firmware/build/bootloader/bootloader.bin           web/firmware/bootloader.bin
cp firmware/build/partition_table/partition-table.bin web/firmware/partition-table.bin
cp firmware/build/ota_data_initial.bin                web/firmware/ota_data_initial.bin
cp firmware/build/yoto_touch.bin                      web/firmware/yoto_touch.bin

bash tools/make_screens.sh web/screens

FW_VER="$(python3 - <<'PYEOF'
import pathlib, re
cfg = pathlib.Path('firmware/main/app/config.h').read_text(encoding='utf-8')
m = re.search(r'YOTO_TOUCH_VERSION\s+"([^"]+)"', cfg)
print(m.group(1) if m else '2.0.0')
PYEOF
)"

python3 - "$FW_VER" <<'PYEOF'
import hashlib, json, pathlib, re, sys

ver = sys.argv[1]
web = pathlib.Path('web')

def sha16(p: pathlib.Path) -> str:
    return hashlib.sha256(p.read_bytes()).hexdigest()[:16]

def part(rel: str, offset: int) -> dict:
    return {'path': f'{rel}?v={sha16(web / rel)}', 'offset': offset}

manifest = {
    'name': 'yoto-touch',
    'version': ver,
    'new_install_prompt_erase': True,
    'builds': [{
        'chipFamily': 'ESP32-P4',
        'parts': [
            part('firmware/bootloader.bin',      0x2000),
            part('firmware/partition-table.bin', 0x8000),
            part('firmware/ota_data_initial.bin', 0xf000),
            part('firmware/yoto_touch.bin',      0x20000),
        ],
    }],
}
(web / 'manifest.json').write_text(json.dumps(manifest, indent=2) + '\n', encoding='utf-8')

manifest_v = sha16(web / 'manifest.json')
installer_v = sha16(web / 'installer.js')
style_v = sha16(web / 'style.css')

index = web / 'index.html'
html = index.read_text(encoding='utf-8')
html, n1 = re.subn(r'manifest="manifest\.json(?:\?v=[0-9a-f]+)?"',
                   f'manifest="manifest.json?v={manifest_v}"', html)
html, n2 = re.subn(r'src="installer\.js(?:\?v=[0-9a-f]+)?"',
                   f'src="installer.js?v={installer_v}"', html)
html, n3 = re.subn(r'href="style\.css(?:\?v=[0-9a-f]+)?"',
                   f'href="style.css?v={style_v}"', html)
if n1 != 1 or n2 != 1 or n3 != 1:
    raise SystemExit(f'Failed to stamp web/index.html (counts: {n1}, {n2}, {n3})')
index.write_text(html, encoding='utf-8')
print(f'Stamped web installer v{ver} (manifest={manifest_v}, installer={installer_v})')
PYEOF

python3 tools/check_installer.py
