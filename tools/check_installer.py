#!/usr/bin/env python3
"""Validate web/manifest.json and web/index.html against firmware flash safety rules."""

import hashlib
import json
import pathlib
import re
import struct
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
WEB = ROOT / "web"

EXPECTED_OFFSETS = {
    0x2000: "firmware/bootloader.bin",
    0x8000: "firmware/partition-table.bin",
    0xF000: "firmware/ota_data_initial.bin",
    0x20000: "firmware/yoto_touch.bin",
}

NVS_START = 0x9000
NVS_END = 0xF000  # 0x9000 + 0x6000


def sha16(path: pathlib.Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()[:16]


def main() -> int:
    manifest_path = WEB / "manifest.json"
    index_path = WEB / "index.html"
    if not manifest_path.is_file():
        print("FAIL: missing web/manifest.json", file=sys.stderr)
        return 1
    if not index_path.is_file():
        print("FAIL: missing web/index.html", file=sys.stderr)
        return 1

    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))

    # new_install_prompt_erase MUST be true so existing users see an UNCHECKED
    # "Erase device" checkbox instead of an unconditional whole-chip erase.
    if manifest.get("new_install_prompt_erase") is not True:
        print("FAIL: manifest.new_install_prompt_erase must be true", file=sys.stderr)
        return 1

    builds = manifest.get("builds", [])
    if len(builds) != 1 or builds[0].get("chipFamily") != "ESP32-P4":
        print("FAIL: manifest must contain a single ESP32-P4 build", file=sys.stderr)
        return 1

    parts = builds[0].get("parts", [])
    if len(parts) != len(EXPECTED_OFFSETS):
        print(f"FAIL: expected {len(EXPECTED_OFFSETS)} parts, got {len(parts)}", file=sys.stderr)
        return 1

    ranges = []
    seen_offsets = set()
    for p in parts:
        off = p.get("offset")
        raw_path = p.get("path", "")
        rel, _, query = raw_path.partition("?")
        if off not in EXPECTED_OFFSETS:
            print(f"FAIL: unexpected flash offset {off}", file=sys.stderr)
            return 1
        if rel != EXPECTED_OFFSETS[off]:
            print(f"FAIL: offset {hex(off)} points to {rel}, expected {EXPECTED_OFFSETS[off]}", file=sys.stderr)
            return 1
        seen_offsets.add(off)

        bin_file = WEB / rel
        if not bin_file.is_file() or bin_file.stat().st_size == 0:
            print(f"FAIL: missing or empty binary {bin_file}", file=sys.stderr)
            return 1

        size = bin_file.stat().st_size
        end = off + size
        if max(off, NVS_START) < min(end, NVS_END):
            print(f"FAIL: {rel} [{hex(off)}..{hex(end)}) overlaps NVS [0x9000..0xf000)", file=sys.stderr)
            return 1

        if rel in ("firmware/bootloader.bin", "firmware/yoto_touch.bin"):
            hdr = bin_file.read_bytes()[:24]
            if len(hdr) < 24:
                print(f"FAIL: {rel} truncated header", file=sys.stderr)
                return 1
            magic = hdr[0]
            chip_id = struct.unpack_from("<H", hdr, 12)[0]
            min_rev, max_rev = struct.unpack_from("<HH", hdr, 15)
            if magic != 0xE9 or chip_id != 18:
                print(
                    f"FAIL: {rel} has magic={hex(magic)} chip_id={chip_id}, expected ESP32-P4 (18)",
                    file=sys.stderr,
                )
                return 1
            if not (min_rev <= 100 <= max_rev and max_rev < 300):
                print(
                    f"FAIL: {rel} targets ESP32-P4 rev {min_rev}..{max_rev}; "
                    "CrowPanel 9\" V1.2 (ECO2) requires CONFIG_ESP32P4_SELECTS_REV_LESS_V3=y",
                    file=sys.stderr,
                )
                return 1

        if query:
            m = re.fullmatch(r"v=([0-9a-f]{16})", query)
            if not m or m.group(1) != sha16(bin_file):
                print(f"FAIL: stale cache hash on {raw_path}", file=sys.stderr)
                return 1
        ranges.append((off, end, rel))

    if seen_offsets != set(EXPECTED_OFFSETS):
        print("FAIL: missing expected part offsets", file=sys.stderr)
        return 1

    ranges.sort()
    for (s1, e1, r1), (s2, e2, r2) in zip(ranges, ranges[1:]):
        if e1 > s2:
            print(f"FAIL: {r1} [..{hex(e1)}) overlaps {r2} [{hex(s2)}..)", file=sys.stderr)
            return 1

    html = index_path.read_text(encoding="utf-8")
    if "<esp-web-install-button" not in html or 'slot="activate"' not in html:
        print("FAIL: web/index.html missing esp-web-install-button or slot='activate'", file=sys.stderr)
        return 1

    m_match = re.search(r'manifest="manifest\.json\?v=([0-9a-f]{16})"', html)
    if not m_match or m_match.group(1) != sha16(manifest_path):
        print("FAIL: web/index.html manifest.json cache hash mismatch", file=sys.stderr)
        return 1

    i_match = re.search(r'src="installer\.js\?v=([0-9a-f]{16})"', html)
    if not i_match or i_match.group(1) != sha16(WEB / "installer.js"):
        print("FAIL: web/index.html installer.js cache hash mismatch", file=sys.stderr)
        return 1

    print(f"OK: web installer verified (v{manifest.get('version')}, 4 parts, NVS safe)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
