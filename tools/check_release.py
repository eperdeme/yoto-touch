#!/usr/bin/env python3
"""Refuse a release whose tag, firmware version, release notes, or manifests disagree."""

import json
import pathlib
import re
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent


def fail(message: str) -> None:
    raise SystemExit(f"release check failed: {message}")


def git(*args: str):
    res = subprocess.run(["git", *args], cwd=ROOT, capture_output=True, text=True, check=False)
    return res.stdout.strip() if res.returncode == 0 else None


def check_tag_on_main(version: str) -> None:
    ref = f"v{version}"
    commit = git("rev-parse", "--verify", f"{ref}^{{commit}}")
    if commit is None:
        print(f"note: {ref} does not exist locally yet, skipping main-ancestry check")
        return

    main_commit = None
    for candidate in ("refs/remotes/origin/main", "refs/heads/main"):
        main_commit = git("rev-parse", "--verify", f"{candidate}^{{commit}}")
        if main_commit is not None:
            break
    if main_commit is None:
        fail("cannot find main to check the tag against; fetch origin and retry")

    if subprocess.run(
        ["git", "merge-base", "--is-ancestor", commit, main_commit],
        cwd=ROOT,
        check=False,
    ).returncode != 0:
        fail(f"{ref} ({commit[:9]}) is not on main ({main_commit[:9]}). Merge to main before tagging.")
    print(f"{ref} is on main ({commit[:9]})")


def main() -> int:
    cfg_text = (ROOT / "firmware" / "main" / "app" / "config.h").read_text(encoding="utf-8")
    m = re.search(r'YOTO_TOUCH_VERSION\s+"([0-9.]+)"', cfg_text)
    if not m:
        fail("could not find YOTO_TOUCH_VERSION in firmware/main/app/config.h")
    source_version = m.group(1)

    manifest_path = ROOT / "web" / "manifest.json"
    if not manifest_path.is_file():
        fail("missing web/manifest.json (run tools/build_web.sh)")
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    manifest_version = str(manifest.get("version", ""))

    tag = (sys.argv[1] if len(sys.argv) > 1 else f"v{source_version}").removeprefix("v")
    versions = {
        "tag": tag,
        "config.h": source_version,
        "web/manifest.json": manifest_version,
    }
    if len(set(versions.values())) != 1:
        fail("version mismatch: " + ", ".join(f"{k}={v}" for k, v in versions.items()))

    check_tag_on_main(tag)

    notes = ROOT / "docs" / "release-notes" / f"v{tag}.md"
    if not notes.is_file():
        fail(f"missing {notes.relative_to(ROOT)} -- write the changelog before tagging")
    body = notes.read_text(encoding="utf-8").strip()
    if len(body) < 120 or "\n" not in body:
        fail(f"{notes.relative_to(ROOT)} is too thin ({len(body)} bytes) to be a changelog")

    chk = subprocess.run([sys.executable, str(ROOT / "tools" / "check_installer.py")], cwd=ROOT, check=False)
    if chk.returncode != 0:
        fail("tools/check_installer.py failed")

    print(f"OK: release v{source_version} verified (changelog {len(body)} bytes)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
