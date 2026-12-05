#!/usr/bin/env bash
# Runs the Windows builds of the C++ tests and the native-window UI scenarios under Wine (Linux), from a MinGW build.
#   scripts/test-windows-wine.sh [build-dir]       needs: wine64 xvfb
# Wine is started with a clean environment on purpose: some CI/sandbox variables make it abort at start-up.
# Not covered under Wine: GNS peer-to-peer between two processes (Wine lacks the GetAdaptersAddresses variant GNS uses).
set -uo pipefail
cd "$(dirname "$0")/.."; ROOT="$PWD"; b="$(cd "${1:-build-mingw}" && pwd)"; WINE="${WINE:-/usr/lib/wine/wine64}"; [ -x "$WINE" ] || WINE="$(command -v wine64 || command -v wine)"
mkdir -p "$HOME/.cache"; export WINEPREFIX="${WINEPREFIX:-$HOME/.cache/gl-wineprefix}"; SERVER="$(dirname "$WINE")/wineserver"; [ -x "$SERVER" ] || SERVER="$(command -v wineserver)"
UI_LOG=${UI_LOG:-}
wine() { env -i PATH=/usr/bin:/bin HOME="$HOME" WINEPREFIX="$WINEPREFIX" WINEDEBUG=-all DISPLAY=:96 GL_CHAT_EXE="Z:${b//\//\\}\\gl_fake_chat.exe" GL_FAKE_CHAT_LOG="Z:/tmp/gl-fake-chat.log" GAMELINK_PIPE='\\.\pipe\GLTest' GAMELINK_GUI_CONFIG="Z:${GUI_CFG//\//\\}" GL_UI_TEST_LOG="${UI_LOG:-}" GL_NO_AUTOCHAT=1 "$WINE" "$@"; }
winet() { local t=$1; shift; timeout "$t" env -i PATH=/usr/bin:/bin HOME="$HOME" WINEPREFIX="$WINEPREFIX" WINEDEBUG=-all DISPLAY=:96 GL_CHAT_EXE="Z:${b//\//\\}\\gl_fake_chat.exe" GL_FAKE_CHAT_LOG="Z:/tmp/gl-fake-chat.log" GAMELINK_PIPE='\\.\pipe\GLTest' GAMELINK_GUI_CONFIG="Z:${GUI_CFG//\//\\}" GL_UI_TEST_LOG="${UI_LOG:-}" GL_NO_AUTOCHAT=1 "$WINE" "$@"; }   # like wine(), but usable with timeout
kill_wine() { env -i WINEPREFIX="$WINEPREFIX" "$SERVER" -k 2>/dev/null; env -i WINEPREFIX="$WINEPREFIX" "$SERVER" -w 2>/dev/null; }
rm -f /tmp/.X96-lock /tmp/.X11-unix/X96; (Xvfb :96 -screen 0 1280x900x24 >/dev/null 2>&1 </dev/null &); sleep 2
fail=0
echo "== C++ unit tests (Windows builds under Wine)"
for t in invite_test identity_test vlan_test firewall_test update_test games_test hosting_test builtin_host_test compat_test lan_test; do
  args=""; case $t in update_test) args=pkg/update/testdata/vectors.json;; lan_test) args=pkg/lan/testdata/vectors.json;; invite_test) args=pkg/invite/testdata/vectors.json;; esac
  out=$(timeout 120 env -i PATH=/usr/bin:/bin HOME="$HOME" WINEPREFIX="$WINEPREFIX" WINEDEBUG=-all DISPLAY=:96 "$WINE" "$b/$t.exe" $args 2>&1 </dev/null | tr -d '\r' | grep -E "checks|FAIL" | tail -3); echo "$t: $out"; echo "$out" | grep -q " 0 failed" || fail=1
done
echo "== native window scenarios (fake service)"
GUI_CFG=/tmp/gl-gui-test.json; rm -f /tmp/gl-fake-chat.log; echo '{"servers":["relay.example.ir:8443"],"name":"Alice","tcpRelay":"auto","autoPlay":false}' > "$GUI_CFG"; kill_wine
(wine "$b/gl_fake_service.exe" >/dev/null 2>&1 </dev/null &); sleep 4
out=$(winet 150 "$b/gamelink_uitest.exe" 2>&1 </dev/null | tr -d '\r'); ui_rc=$?; if [ "$ui_rc" -eq 0 ] && echo "$out" | grep -q " 0 failed"; then echo "$out" | grep -E "FAIL|checks|CRASH"; else echo "gamelink_uitest.exe failed (exit=$ui_rc); full output follows:"; printf "%s\n" "$out"; fail=1; fi
kill_wine; pkill -x Xvfb; exit $fail
