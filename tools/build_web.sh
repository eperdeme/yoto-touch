#!/usr/bin/env bash
# Build firmware binaries + rendered UI screenshots + dual-channel (Stable / Unstable)
# web/ installer bundle with bundled release notes and cache-busted manifests.
# Usage:
#   bash tools/build_web.sh
#   SKIP_FIRMWARE_BUILD=1 bash tools/build_web.sh   # reuse existing firmware/build/
#
# Optional env vars (set in CI Pages deploys to keep Stable on the latest release):
#   STABLE_BINS_DIR=/path/to/dir   (containing bootloader.bin, partition-table.bin, ota_data_initial.bin, yoto_touch.bin)
#   STABLE_TAG=v2.0.2
#   STABLE_PUBLISHED_AT=2026-12-16T18:00:00Z
#   STABLE_URL=https://github.com/eperdeme/yoto-touch/releases/tag/v2.0.2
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

mkdir -p web/firmware web/stable/firmware web/unstable/firmware web/release-notes

BINS=(
  "firmware/build/bootloader/bootloader.bin:bootloader.bin"
  "firmware/build/partition_table/partition-table.bin:partition-table.bin"
  "firmware/build/ota_data_initial.bin:ota_data_initial.bin"
  "firmware/build/yoto_touch.bin:yoto_touch.bin"
)

for entry in "${BINS[@]}"; do
  src="${entry%%:*}"
  dst="${entry##*:}"
  cp "$src" "web/unstable/firmware/$dst"
done

STABLE_SRC=""
if [ -n "${STABLE_BINS_DIR:-}" ] && [ -n "${STABLE_TAG:-}" ]; then
  if [ -f "${STABLE_BINS_DIR}/bootloader.bin" ] && \
     [ -f "${STABLE_BINS_DIR}/partition-table.bin" ] && \
     [ -f "${STABLE_BINS_DIR}/ota_data_initial.bin" ] && \
     [ -f "${STABLE_BINS_DIR}/yoto_touch.bin" ]; then
    STABLE_SRC="$STABLE_BINS_DIR"
  fi
fi

for entry in "${BINS[@]}"; do
  src="${entry%%:*}"
  dst="${entry##*:}"
  if [ -n "$STABLE_SRC" ]; then
    cp "${STABLE_SRC}/${dst}" "web/stable/firmware/${dst}"
    cp "${STABLE_SRC}/${dst}" "web/firmware/${dst}"
  else
    cp "$src" "web/stable/firmware/${dst}"
    cp "$src" "web/firmware/${dst}"
  fi
done

bash tools/make_screens.sh web/screens

FW_VER="$(python3 - <<'PYEOF'
import pathlib, re
cfg = pathlib.Path('firmware/main/app/config.h').read_text(encoding='utf-8')
m = re.search(r'YOTO_TOUCH_VERSION\s+"([^"]+)"', cfg)
print(m.group(1) if m else '2.0.0')
PYEOF
)"

python3 - "$FW_VER" <<'PYEOF'
import hashlib, json, os, pathlib, re, shutil, subprocess, sys

fw_ver = sys.argv[1]
web = pathlib.Path('web')
notes_src_dir = pathlib.Path('docs/release-notes')
notes_dst_dir = web / 'release-notes'


def sha16(p: pathlib.Path) -> str:
    return hashlib.sha256(p.read_bytes()).hexdigest()[:16]


def sha64(p: pathlib.Path) -> str:
    return hashlib.sha256(p.read_bytes()).hexdigest()


def write_manifest(base_dir: pathlib.Path, name: str, version: str) -> pathlib.Path:
    def part(rel: str, offset: int) -> dict:
        full_sha = sha64(base_dir / rel)
        return {'path': f'{rel}?v={full_sha[:16]}', 'offset': offset, 'sha256': full_sha}

    manifest = {
        'name': name,
        'version': version,
        'new_install_prompt_erase': True,
        'builds': [{
            'chipFamily': 'ESP32-P4',
            'parts': [
                part('firmware/bootloader.bin', 0x2000),
                part('firmware/partition-table.bin', 0x8000),
                part('firmware/ota_data_initial.bin', 0xF000),
                part('firmware/yoto_touch.bin', 0x20000),
            ],
        }],
    }
    out = base_dir / 'manifest.json'
    out.write_text(json.dumps(manifest, indent=2) + '\n', encoding='utf-8')
    return out


def git_out(*args: str) -> str:
    res = subprocess.run(['git', *args], capture_output=True, text=True, check=False)
    return res.stdout.strip() if res.returncode == 0 else ''


def semver_key(tag: str) -> tuple:
    nums = [int(x) for x in re.findall(r'\d+', tag)]
    return tuple(nums)


# 1. Copy release notes & generate sorted index.json
for old in notes_dst_dir.glob('*'):
    if old.is_file():
        old.unlink()

release_entries = []
if notes_src_dir.is_dir():
    files = sorted(notes_src_dir.glob('v*.md'), key=lambda p: semver_key(p.stem), reverse=True)
    for f in files:
        shutil.copy2(f, notes_dst_dir / f.name)
        tag = f.stem
        release_entries.append({
            'tag': tag,
            'version': tag.lstrip('v'),
            'path': f'release-notes/{f.name}',
        })

(notes_dst_dir / 'index.json').write_text(
    json.dumps(release_entries, indent=2) + '\n',
    encoding='utf-8',
)

# 2. Compute Stable & Unstable metadata
stable_tag = os.environ.get('STABLE_TAG', '').strip()
stable_bins_used = bool(
    os.environ.get('STABLE_BINS_DIR', '').strip()
    and stable_tag
    and all((pathlib.Path(os.environ['STABLE_BINS_DIR']) / n).is_file()
            for n in ('bootloader.bin', 'partition-table.bin', 'ota_data_initial.bin', 'yoto_touch.bin'))
)
stable_released = bool(stable_tag)
stable_ver = stable_tag.lstrip('v') if stable_tag else fw_ver
effective_stable_tag = stable_tag if stable_tag else f'v{stable_ver}'
stable_published_at = os.environ.get('STABLE_PUBLISHED_AT', '').strip()
stable_url = (
    os.environ.get('STABLE_URL', '').strip()
    or (f'https://github.com/eperdeme/yoto-touch/releases/tag/{effective_stable_tag}'
        if stable_released else 'https://github.com/eperdeme/yoto-touch/releases')
)

short_sha = git_out('rev-parse', '--short', 'HEAD') or 'dev'
full_sha = git_out('rev-parse', 'HEAD') or ''
commit_date = git_out('show', '-s', '--format=%cI', 'HEAD') or ''
commit_subject = git_out('show', '-s', '--format=%s', 'HEAD') or 'Latest main build'

commits_ahead = 0
changes = []
if effective_stable_tag and git_out('rev-parse', '--verify', f'{effective_stable_tag}^{{commit}}'):
    cnt = git_out('rev-list', '--count', f'{effective_stable_tag}..HEAD')
    commits_ahead = int(cnt) if cnt.isdigit() else 0
    if commits_ahead > 0:
        raw_changes = git_out('log', '--format=%s', '-n', '15', f'{effective_stable_tag}..HEAD')
        changes = [line.strip() for line in raw_changes.splitlines() if line.strip()]

unstable_ver = f'{fw_ver}-dev+{short_sha}'

# 3. Write manifests (root + stable/ + unstable/)
root_manifest = write_manifest(web, 'yoto-touch', stable_ver)
stable_manifest = write_manifest(web / 'stable', 'yoto-touch (Stable)', stable_ver)
unstable_manifest = write_manifest(web / 'unstable', 'yoto-touch (Unstable)', unstable_ver)

# 4. Write web/editions.json
editions = {
    'repository': 'eperdeme/yoto-touch',
    'editions': [
        {
            'id': 'stable',
            'name': 'Stable',
            'badge': 'Recommended' if stable_released else 'Current',
            'version': stable_ver,
            'tag': effective_stable_tag,
            'released': stable_released,
            'fromReleaseAssets': stable_bins_used,
            'publishedAt': stable_published_at,
            'manifest': f'stable/manifest.json?v={sha16(stable_manifest)}',
            'releaseUrl': stable_url,
            'notesPath': (
                f'release-notes/{effective_stable_tag}.md'
                if (notes_dst_dir / f'{effective_stable_tag}.md').is_file()
                else ''
            ),
            'description': (
                f'Official tagged release {effective_stable_tag}. Recommended for everyday use.'
                if stable_released
                else f'Current main build (v{stable_ver}); publish tag v{stable_ver} to cut a GitHub Release.'
            ),
        },
        {
            'id': 'unstable',
            'name': 'Unstable (main)',
            'badge': 'Preview',
            'version': unstable_ver,
            'commit': short_sha,
            'commitFull': full_sha,
            'commitDate': commit_date,
            'commitSubject': commit_subject,
            'commitsAhead': commits_ahead,
            'changes': changes,
            'manifest': f'unstable/manifest.json?v={sha16(unstable_manifest)}',
            'commitUrl': (
                f'https://github.com/eperdeme/yoto-touch/commit/{full_sha}'
                if full_sha else 'https://github.com/eperdeme/yoto-touch/commits/main'
            ),
            'description': (
                f'Latest build from main ({commits_ahead} commit{"s" if commits_ahead != 1 else ""} ahead of {effective_stable_tag}).'
                if commits_ahead > 0
                else f'Latest build from main (matches {effective_stable_tag}).'
            ),
        },
    ],
}
(web / 'editions.json').write_text(json.dumps(editions, indent=2) + '\n', encoding='utf-8')

# 5. Stamp cache keys in web/index.html
manifest_v = sha16(root_manifest)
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
print(f'Stamped web installer (stable={stable_ver}, unstable={unstable_ver}, manifest={manifest_v})')
PYEOF

python3 tools/check_installer.py
