# Releasing

Build: the `mingw-wine` CI job (Linux, MinGW-w64) and the `windows` job (MSVC) each produce `dist/GameLink-<version>-portable.zip`, `GameLink-<version>-Setup.exe` (NSIS) and `SHA256SUMS.txt` (artifact `gamelink-windows-x64`). Tag `vX.Y.Z` to build with that version; other builds are `0.0.0-dev`. Needs `scripts/fetch-gbe.sh` (pinned, SHA-256 verified) and `scripts/fetch-wintun.sh` (pinned; **verify the hash in `third_party/wintun.sha256`** once). Installer: `/S` silent, `/ALLUSERS` lets every Windows user control the service (default: only the installing account).

Signed updates (clients accept nothing else; a hijacked download server cannot ship code):
1. Once, on an offline machine: `gl-release keygen -out release.key` → prints the public key. Put it in `gui/pinned_keys.txt` (two lines = key rotation) and rebuild. **Keep `release.key` offline and backed up**; until a key is pinned, updates are disabled.
2. Per release: `gl-release manifest -version 1.2.3 -base https://updates.example.org/dl -notes "…" GameLink-1.2.3-Setup.exe > latest.json`, then `gl-release sign -key release.key latest.json` (writes `latest.json.sig`), upload the three files. Users enter `https://updates.example.org/dl/latest.json` in the window's Settings -> Updates.
3. Clients verify: signature against the pinned key(s), `https` downloads only, version strictly newer (no rollback), `min_version`, exact size and SHA-256 of each file, safe file names; the update is re-verified at install time.
Authenticode code-signing of the exes/installer (to avoid SmartScreen warnings) is a separate purchase/step and not configured.
