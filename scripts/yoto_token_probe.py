#!/usr/bin/env python3
"""Probe Yoto (Auth0) token lifetimes.

Confirms what is knowable in a single run:
  - access-token TTL (decoded from the JWT `exp`/`iat`)
  - whether refresh tokens ROTATE (the value changes on each refresh)
  - refresh-token format (opaque vs JWT)
  - the `expires_in` the server reports for the access token

What it CANNOT read in one run:
  - the refresh-token ABSOLUTE lifetime and INACTIVITY lifetime. Those are
    Auth0 tenant settings, not exposed by any endpoint. Use --watch to confirm
    them empirically over time (the chain keeps working until the absolute cap
    is hit, even with daily use).

Usage:
  export YOTO_CLIENT_ID=xxxxxxxx
  export YOTO_REFRESH_TOKEN=yyyyyyyy      # from the device NVS dump
  python3 scripts/yoto_token_probe.py             # one refresh, print findings
  python3 scripts/yoto_token_probe.py --watch 6h  # refresh every 6h, log to file

Secrets: read only from env vars. Never commit a refresh token. The script
prints only short prefixes of tokens, never the full value.
"""
import argparse
import base64
import json
import os
import sys
import time
import urllib.parse
import urllib.request
from datetime import datetime, timezone

AUTH_BASE = "https://login.yotoplay.com"
TOKEN_ENDPOINT = AUTH_BASE + "/oauth/token"


def b64url_decode(seg: str) -> bytes:
    seg += "=" * (-len(seg) % 4)
    return base64.urlsafe_b64decode(seg)


def decode_jwt(token: str):
    """Return (header, payload) dicts if token looks like a JWT, else None."""
    parts = token.split(".")
    if len(parts) != 3:
        return None
    try:
        header = json.loads(b64url_decode(parts[0]))
        payload = json.loads(b64url_decode(parts[1]))
        return header, payload
    except Exception:
        return None


def fmt_ts(epoch: int) -> str:
    return datetime.fromtimestamp(epoch, tz=timezone.utc).isoformat()


def short(tok: str) -> str:
    return f"{tok[:6]}…{tok[-4:]} (len={len(tok)})" if tok else "(empty)"


def refresh(client_id: str, refresh_token: str):
    body = urllib.parse.urlencode({
        "grant_type": "refresh_token",
        "client_id": client_id,
        "refresh_token": refresh_token,
    }).encode()
    req = urllib.request.Request(
        TOKEN_ENDPOINT, data=body,
        headers={"Content-Type": "application/x-www-form-urlencoded"},
        method="POST",
    )
    try:
        with urllib.request.urlopen(req, timeout=20) as resp:
            return resp.status, json.loads(resp.read())
    except urllib.error.HTTPError as e:
        return e.code, json.loads(e.read())


def analyse(status: int, data: dict, old_refresh: str):
    print(f"  HTTP {status}")
    if status != 200:
        print(f"  error: {data.get('error')} - {data.get('error_description')}")
        return None
    access = data.get("access_token", "")
    new_refresh = data.get("refresh_token", "")
    expires_in = data.get("expires_in")
    print(f"  access_token:  {short(access)}")
    print(f"  expires_in:    {expires_in} s ({expires_in/3600:.2f} h)  <-- ACCESS token TTL")
    print(f"  scope:         {data.get('scope')}")

    # Access token JWT details
    decoded = decode_jwt(access)
    if decoded:
        _, payload = decoded
        iat, exp = payload.get("iat"), payload.get("exp")
        if iat and exp:
            print(f"  access iat:    {fmt_ts(iat)}")
            print(f"  access exp:    {fmt_ts(exp)}  (TTL {(exp - iat)/3600:.2f} h)")

    # Rotation check
    if new_refresh:
        rotated = new_refresh != old_refresh
        print(f"  refresh_token: {short(new_refresh)}")
        print(f"  ROTATED:       {'YES — old token now invalid' if rotated else 'no — same value returned'}")
        rdec = decode_jwt(new_refresh)
        print(f"  refresh format: {'JWT (has exp claim)' if rdec else 'opaque (no readable expiry)'}")
        if rdec:
            _, rp = rdec
            if rp.get("exp"):
                print(f"  refresh exp:   {fmt_ts(rp['exp'])}  <-- ABSOLUTE lifetime (rare)")
    else:
        print("  refresh_token: (none returned — rotation OFF or not granted)")
    return new_refresh or old_refresh


def parse_interval(s: str) -> int:
    s = s.strip().lower()
    mult = {"s": 1, "m": 60, "h": 3600, "d": 86400}
    if s[-1] in mult:
        return int(float(s[:-1]) * mult[s[-1]])
    return int(s)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--watch", metavar="INTERVAL",
                    help="repeat refresh every INTERVAL (e.g. 6h, 30m) to find the "
                         "absolute lifetime empirically; logs to yoto_token_watch.log")
    args = ap.parse_args()

    client_id = os.environ.get("YOTO_CLIENT_ID")
    refresh_token = os.environ.get("YOTO_REFRESH_TOKEN")
    if not client_id or not refresh_token:
        sys.exit("Set YOTO_CLIENT_ID and YOTO_REFRESH_TOKEN env vars first.")

    print(f"client_id: {short(client_id)}")
    print(f"start refresh_token: {short(refresh_token)}\n")

    if not args.watch:
        print("Single refresh:")
        analyse(*refresh(client_id, refresh_token), refresh_token)
        print("\nNote: absolute refresh lifetime cannot be read in one run.")
        print("Re-run with --watch 6h over several days to confirm it.")
        return

    interval = parse_interval(args.watch)
    log = open("yoto_token_watch.log", "a")
    chain_start = time.time()
    print(f"Watching: refresh every {interval}s. Ctrl-C to stop.\n")
    while True:
        ts = datetime.now(timezone.utc).isoformat()
        status, data = refresh(client_id, refresh_token)
        print(f"[{ts}]")
        new = analyse(status, data, refresh_token)
        elapsed_h = (time.time() - chain_start) / 3600
        line = json.dumps({
            "ts": ts, "status": status,
            "chain_age_h": round(elapsed_h, 2),
            "error": data.get("error"),
            "expires_in": data.get("expires_in"),
            "rotated": bool(data.get("refresh_token")),
        })
        log.write(line + "\n")
        log.flush()
        if status != 200:
            print(f"\n*** CHAIN DIED after {elapsed_h:.2f} h ({elapsed_h/24:.2f} days) ***")
            print("That elapsed time is the refresh-token absolute (or inactivity) lifetime.")
            break
        refresh_token = new
        time.sleep(interval)


if __name__ == "__main__":
    main()
