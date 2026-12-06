#!/usr/bin/env bash
# Assembles the Windows distribution from a finished build.
#   scripts/package-windows.sh <version> [build-dir]
# Needs in <build-dir> (default build/): gamelink-svc.exe gl_ctl.exe gamelink-overlay.exe gamelink.exe gamelink-server.exe (scripts/build-server-windows.sh). Optional but needed at run time:
# wintun/amd64/wintun.dll (scripts/fetch-wintun.sh) and compat/gbe (scripts/fetch-gbe.sh) - missing ones are warned about, not fatal. Produces dist/GameLink-<version>-portable.zip,
# dist/GameLink-<version>-Setup.exe (when makensis is available) and dist/SHA256SUMS.txt.
set -euo pipefail
cd "$(dirname "$0")/.."
ver="${1:?version}"; b="${2:-build}"; stage="dist/GameLink-$ver"
# Prefer LLVM's PE-aware objdump on the MSVC runner; the MinGW-prefixed tool is not installed there.
PE_OBJDUMP="${OBJDUMP:-}"
if [ -z "$PE_OBJDUMP" ]; then
  for candidate in llvm-objdump "/c/Program Files/LLVM/bin/llvm-objdump.exe" objdump; do
    if command -v "$candidate" >/dev/null 2>&1; then PE_OBJDUMP="$(command -v "$candidate")"; break; fi
    if [ -x "$candidate" ]; then PE_OBJDUMP="$candidate"; break; fi
  done
fi
[ -n "$PE_OBJDUMP" ] || { echo "ERROR: no PE-capable objdump found for package checks" >&2; exit 2; }
for f in gamelink-svc.exe gl_ctl.exe gamelink-overlay.exe gamelink.exe gamelink-server.exe; do [ -f "$b/$f" ] || { echo "missing $b/$f" >&2; exit 1; }; done
[ -f profiles/games.json ] || { echo "missing profiles/games.json" >&2; exit 1; }
for f in "$b/wintun/amd64/wintun.dll" compat/gbe/x64/steam_api64.dll compat/gbe/x86/steam_api.dll; do [ -f "$f" ] || echo "WARNING: $f is missing; the package will not be complete (see scripts/fetch-wintun.sh, scripts/fetch-gbe.sh)" >&2; done
rm -rf dist && mkdir -p "$stage/chat" "$stage/gbe/x64" "$stage/gbe/x86" "$stage/profiles" "$stage/licenses"
cp "$b"/gamelink-svc.exe "$b"/gl_ctl.exe "$b"/gamelink-overlay.exe "$b"/gamelink.exe "$stage/"
STRIP="${STRIP:-$(command -v x86_64-w64-mingw32-strip || command -v strip || true)}"; [ -n "$STRIP" ] && [ "${NO_STRIP:-}" != 1 ] && "$STRIP" "$stage"/*.exe 2>/dev/null || true
cp "$b/gamelink-server.exe" "$stage/"   # after the strip: a Go binary is not stripped with the MinGW tool
if [ -f "$b/chat/gamelink-chat.exe" ]; then
  mkdir -p "$stage/chat" && cp -r "$b"/chat/* "$stage/chat/"
  # a chat that starts but cannot do voice / has no Qt platform plugin is worse than no chat: refuse to package an incomplete folder
  miss=0; for f in gamelink-chat.exe Qt6Core.dll Qt6Gui.dll Qt6Widgets.dll Qt6Network.dll Qt6Multimedia.dll platforms/qwindows.dll; do [ -f "$stage/chat/$f" ] || { echo "ERROR: chat package is missing $f"; miss=1; }; done
  ls "$stage"/chat/multimedia/*.dll >/dev/null 2>&1 || { echo "ERROR: chat package has no Qt Multimedia backend plugin (chat/multimedia/*.dll)"; miss=1; }
  if "$PE_OBJDUMP" -p "$stage/chat/gamelink-chat.exe" 2>/dev/null | grep -qi "DLL Name: .*opus"; then ls "$stage"/chat/*opus*.dll >/dev/null 2>&1 || { echo "ERROR: chat needs an Opus DLL that is not packaged"; miss=1; }; fi
  if "$PE_OBJDUMP" -p "$stage/chat/gamelink-chat.exe" 2>/dev/null | grep -qi "DLL Name: .*vpx"; then ls "$stage"/chat/*vpx*.dll >/dev/null 2>&1 || { echo "ERROR: chat needs a libvpx DLL that is not packaged"; miss=1; }; fi   # a static libvpx needs no DLL
  if "$PE_OBJDUMP" -p "$stage/chat/gamelink-chat.exe" 2>/dev/null | grep -qi "DLL Name: libcrypto"; then ls "$stage"/chat/libcrypto*.dll >/dev/null 2>&1 || { echo "ERROR: chat needs libcrypto but it is not packaged"; miss=1; }; fi
  [ $miss = 0 ] || exit 1
  # The chat EXE is checked at object level by check-chat-avx1.sh, as are Opus;
  # build-libvpx.sh checks every libvpx object before the temporary build tree is removed.
  # Do not scan the linked EXE here: MSVC folds code into anonymous .text sections,
  # hiding function-level CPUID dispatch and causing false AVX2 failures.
  # Opus/libvpx runtime DLLs are built with AVX2/AVX-512 disabled and checked
  # at their original object files before packaging. Do not run the generic strict
  # scanner on libcrypto: OpenSSL contains CPUID-dispatched AVX2/AVX-512 routines
  # in its DLL, so a flat PE scan reports code paths it only executes on capable CPUs.
  for f in "$stage"/chat/*opus*.dll "$stage"/chat/*vpx*.dll; do [ -f "$f" ] && OBJDUMP="$PE_OBJDUMP" scripts/check-cpu-features.sh "$f" --strict; done
else
  [ "${GL_REQUIRE_CHAT:-0}" = 1 ] && { echo "ERROR: $b/chat/gamelink-chat.exe is missing (scripts/build-chat-windows.cmd) and GL_REQUIRE_CHAT=1"; exit 1; }
  echo "WARNING: $b/chat/gamelink-chat.exe is missing (scripts/build-chat-windows.cmd); the installer will be built WITHOUT chat"
fi
[ -f "$b/wintun/amd64/wintun.dll" ] && cp "$b/wintun/amd64/wintun.dll" "$stage/wintun.dll"
[ -f compat/gbe/x64/steam_api64.dll ] && cp compat/gbe/x64/steam_api64.dll "$stage/gbe/x64/"; [ -f compat/gbe/x86/steam_api.dll ] && cp compat/gbe/x86/steam_api.dll "$stage/gbe/x86/"
cp profiles/games.json "$stage/profiles/"; cp -r licenses/* "$stage/licenses/" 2>/dev/null || true
cat > "$stage/install-service.cmd" <<'CMD'
@echo off
rem Run as administrator. Registers the GameLink service (starts at boot) and starts it.
rem Add --allow-all-users to let every interactive Windows user control it (default: only the account running this).
"%~dp0gamelink-svc.exe" --install %*
if errorlevel 1 exit /b 1
sc start GameLinkSvc
netsh advfirewall firewall add rule name="GameLink LAN discovery" dir=in action=allow protocol=UDP localport=47731 program="%~dp0gamelink-svc.exe" remoteip=LocalSubnet profile=private,domain >nul
echo Done. Open gamelink.exe.
CMD
cat > "$stage/uninstall-service.cmd" <<'CMD'
@echo off
rem Run as administrator. Stops and removes the service (any game it changed is restored first).
"%~dp0gamelink-svc.exe" --uninstall
netsh advfirewall firewall delete rule name="GameLink LAN discovery" >nul
echo Removed. Your identity and settings stay in %ProgramData%\GameLink (delete that folder to forget them).
CMD
cat > "$stage/README-portable.txt" <<TXT
GameLink $ver (portable)
1. Right-click install-service.cmd -> Run as administrator   (once)
2. Open gamelink.exe
Optional: gamelink-overlay.exe shows members and ping over windowed/borderless games (Ctrl+Shift+F10 toggles, F11 quits).
To remove: uninstall-service.cmd (as administrator), then delete this folder.
TXT
(cd dist && if command -v zip >/dev/null 2>&1; then zip -qr "GameLink-$ver-portable.zip" "GameLink-$ver"; else 7z a -tzip -bso0 "GameLink-$ver-portable.zip" "GameLink-$ver"; fi)
if command -v makensis >/dev/null 2>&1 || [ -x "/c/Program Files (x86)/NSIS/makensis.exe" ]; then
  NS="$(command -v makensis || echo '/c/Program Files (x86)/NSIS/makensis.exe')"
  "$NS" -V2 -DVERSION="$ver" -DSTAGE="$(cd "$stage" && pwd -W 2>/dev/null || pwd)" -DOUT="$(pwd -W 2>/dev/null || pwd)/dist/GameLink-$ver-Setup.exe" installer/gamelink.nsi
else echo "makensis not found: skipping the installer" >&2; fi
(cd dist && sha256sum *.zip *.exe 2>/dev/null > SHA256SUMS.txt; cat SHA256SUMS.txt)
