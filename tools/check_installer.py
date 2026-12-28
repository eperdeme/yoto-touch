#!/usr/bin/env python3
"""Validate web/ installer manifests, editions.json, NVS safety, and ESP32-P4 headers."""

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


def validate_manifest(manifest_path: pathlib.Path, base_dir: pathlib.Path) -> dict:
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    label = manifest_path.relative_to(ROOT)

    # new_install_prompt_erase MUST be true so existing users see an UNCHECKED
    # "Erase device" checkbox instead of an unconditional whole-chip erase.
    if manifest.get("new_install_prompt_erase") is not True:
        raise SystemExit(f"FAIL: {label} new_install_prompt_erase must be true")

    builds = manifest.get("builds", [])
    if len(builds) != 1 or builds[0].get("chipFamily") != "ESP32-P4":
        raise SystemExit(f"FAIL: {label} must contain a single ESP32-P4 build")

    parts = builds[0].get("parts", [])
    if len(parts) != len(EXPECTED_OFFSETS):
        raise SystemExit(f"FAIL: {label} expected {len(EXPECTED_OFFSETS)} parts, got {len(parts)}")

    ranges = []
    seen_offsets = set()
    for p in parts:
        off = p.get("offset")
        raw_path = p.get("path", "")
        rel, _, query = raw_path.partition("?")
        if off not in EXPECTED_OFFSETS:
            raise SystemExit(f"FAIL: {label} unexpected flash offset {off}")
        if rel != EXPECTED_OFFSETS[off]:
            raise SystemExit(f"FAIL: {label} offset {hex(off)} points to {rel}, expected {EXPECTED_OFFSETS[off]}")
        seen_offsets.add(off)

        bin_file = base_dir / rel
        if not bin_file.is_file() or bin_file.stat().st_size == 0:
            raise SystemExit(f"FAIL: {label} missing or empty binary {bin_file}")

        size = bin_file.stat().st_size
        end = off + size
        if max(off, NVS_START) < min(end, NVS_END):
            raise SystemExit(f"FAIL: {label} {rel} [{hex(off)}..{hex(end)}) overlaps NVS [0x9000..0xf000)")

        if rel in ("firmware/bootloader.bin", "firmware/yoto_touch.bin"):
            hdr = bin_file.read_bytes()[:24]
            if len(hdr) < 24:
                raise SystemExit(f"FAIL: {label} {rel} truncated header")
            magic = hdr[0]
            chip_id = struct.unpack_from("<H", hdr, 12)[0]
            min_rev, max_rev = struct.unpack_from("<HH", hdr, 15)
            if magic != 0xE9 or chip_id != 18:
                raise SystemExit(
                    f"FAIL: {label} {rel} has magic={hex(magic)} chip_id={chip_id}, expected ESP32-P4 (18)"
                )
            if not (min_rev <= 100 <= max_rev and max_rev < 300):
                raise SystemExit(
                    f"FAIL: {label} {rel} targets ESP32-P4 rev {min_rev}..{max_rev}; "
                    "CrowPanel 9\" V1.2 (ECO2) requires CONFIG_ESP32P4_SELECTS_REV_LESS_V3=y"
                )

        m = re.fullmatch(r"v=([0-9a-f]{16})", query)
        if not m or m.group(1) != sha16(bin_file):
            raise SystemExit(f"FAIL: {label} stale or missing cache hash on {raw_path}")
        if "sha256" in p:
            full_sha = hashlib.sha256(bin_file.read_bytes()).hexdigest()
            if p["sha256"] != full_sha:
                raise SystemExit(f"FAIL: {label} sha256 mismatch on {rel}")
        ranges.append((off, end, rel))

    if seen_offsets != set(EXPECTED_OFFSETS):
        raise SystemExit(f"FAIL: {label} missing expected part offsets")

    ranges.sort()
    for (s1, e1, r1), (s2, e2, r2) in zip(ranges, ranges[1:]):
        if e1 > s2:
            raise SystemExit(f"FAIL: {label} {r1} [..{hex(e1)}) overlaps {r2} [{hex(s2)}..)")

    return manifest


def main() -> int:
    manifest_path = WEB / "manifest.json"
    index_path = WEB / "index.html"
    if not manifest_path.is_file():
        print("FAIL: missing web/manifest.json", file=sys.stderr)
        return 1
    if not index_path.is_file():
        print("FAIL: missing web/index.html", file=sys.stderr)
        return 1

    manifest = validate_manifest(manifest_path, WEB)
    validated = ["root"]

    for channel in ("stable", "unstable"):
        ch_manifest = WEB / channel / "manifest.json"
        if ch_manifest.is_file():
            validate_manifest(ch_manifest, WEB / channel)
            validated.append(channel)

    editions_path = WEB / "editions.json"
    if editions_path.is_file():
        editions_data = json.loads(editions_path.read_text(encoding="utf-8"))
        editions = {e.get("id"): e for e in editions_data.get("editions", [])}
        if "stable" not in editions or "unstable" not in editions:
            print("FAIL: web/editions.json must include stable and unstable editions", file=sys.stderr)
            return 1
        for eid in ("stable", "unstable"):
            raw_m = editions[eid].get("manifest", "")
            rel_m, _, q_m = raw_m.partition("?")
            m_file = WEB / rel_m
            if not m_file.is_file():
                print(f"FAIL: web/editions.json {eid} missing manifest {rel_m}", file=sys.stderr)
                return 1
            mm = re.fullmatch(r"v=([0-9a-f]{16})", q_m)
            if not mm or mm.group(1) != sha16(m_file):
                print(f"FAIL: web/editions.json {eid} stale cache hash on {raw_m}", file=sys.stderr)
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

    s_match = re.search(r'href="style\.css\?v=([0-9a-f]{16})"', html)
    if not s_match or s_match.group(1) != sha16(WEB / "style.css"):
        print("FAIL: web/index.html style.css cache hash mismatch", file=sys.stderr)
        return 1

    print(f"OK: web installer verified (v{manifest.get('version')}, channels={','.join(validated)}, 4 parts, NVS safe)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
