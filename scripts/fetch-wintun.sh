#!/usr/bin/env bash
# Downloads Wintun (the virtual network adapter driver/DLL), verifies the pinned SHA-256 and extracts the DLLs.
#   scripts/fetch-wintun.sh [outdir]      -> outdir/amd64/wintun.dll, outdir/x86/wintun.dll   (default: build/wintun)
# Fails closed: a download that does not match third_party/wintun.sha256 is never used.
set -euo pipefail
cd "$(dirname "$0")/.."
out="${1:-build/wintun}"; ver="0.14.1"; zip="wintun-$ver.zip"; url="https://www.wintun.net/builds/$zip"
want="$(grep -E "^[0-9a-f]{64}  $zip$" third_party/wintun.sha256 | cut -d' ' -f1)"
[ -n "$want" ] || { echo "no pinned hash for $zip in third_party/wintun.sha256" >&2; exit 1; }
mkdir -p "$out" && tmp="$(mktemp -d)"; trap 'rm -rf "$tmp"' EXIT
curl -fsSL --retry 3 -o "$tmp/$zip" "$url"
got="$(sha256sum "$tmp/$zip" | cut -d' ' -f1)"
if [ "$got" != "$want" ]; then echo "SHA-256 mismatch for $zip: got $got, pinned $want" >&2; exit 1; fi
if command -v unzip >/dev/null 2>&1; then unzip -q -o "$tmp/$zip" -d "$tmp/x"; else 7z x -y -o"$tmp/x" "$tmp/$zip" >/dev/null; fi
for a in amd64 x86; do mkdir -p "$out/$a"; cp "$tmp/x/wintun/bin/$a/wintun.dll" "$out/$a/wintun.dll"; done
echo "wintun $ver verified -> $out"
