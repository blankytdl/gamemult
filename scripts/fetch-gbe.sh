#!/usr/bin/env bash
# Downloads the pinned GBE (Goldberg fork, LGPL-3.0) Windows release, verifies its SHA-256, and unpacks the
# regular x64/x86 steam_api DLLs into compat/gbe/. The DLLs stay SEPARATE and REPLACEABLE (LGPL-3.0 section 4).
# To use your own build instead, drop your steam_api64.dll / steam_api.dll into compat/gbe/x64 and compat/gbe/x86.
set -euo pipefail
TAG="release-2026_09_27"
ASSET="emu-win-release-vs22.7z"
SHA256="300186c34f49a9ea75b33ce2af299267cc1dad0225cf45e81a229578d4e11c85"
DEST="$(cd "$(dirname "$0")/.." && pwd)/compat/gbe"
TMP="$(mktemp -d)"; trap 'rm -rf "$TMP"' EXIT
curl -fsSL -o "$TMP/$ASSET" "https://github.com/Detanup01/gbe_fork/releases/download/$TAG/$ASSET"
echo "$SHA256  $TMP/$ASSET" | sha256sum -c -
7z x -y -o"$TMP/x" "$TMP/$ASSET" >/dev/null
mkdir -p "$DEST/x64" "$DEST/x86"
cp "$TMP/x/release/regular/x64/steam_api64.dll" "$DEST/x64/"; cp "$TMP/x/release/regular/x86/steam_api.dll" "$DEST/x86/"
cp "$TMP/x/release/CREDITS.md" "$DEST/CREDITS.md"
printf 'GBE (Detanup01/gbe_fork) %s, LGPL-3.0. Source: https://github.com/Detanup01/gbe_fork/tree/%s\nThese DLLs are unmodified upstream release binaries; replace them with your own build if you wish.\n' "$TAG" "$TAG" > "$DEST/SOURCE.txt"
echo "GBE $TAG installed to $DEST"
