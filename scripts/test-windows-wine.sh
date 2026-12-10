#!/usr/bin/env bash
# Runs the Windows builds of the C++ tests and the native-window UI scenarios under Wine (Linux), from a MinGW build.
#   scripts/test-windows-wine.sh [build-dir]       needs: wine64 xvfb
# Wine is started with a clean environment on purpose: some CI/sandbox variables make it abort at start-up.
# Not covered under Wine: GNS peer-to-peer between two processes (Wine lacks the GetAdaptersAddresses variant GNS uses).
set -uo pipefail
cd "$(dirname "$0")/.."; ROOT="$PWD"; b="$(cd "${1:-build-mingw}" && pwd)"; WINE="${WINE:-/usr/lib/wine/wine64}"; [ -x "$WINE" ] || WINE="$(command -v wine64 || command -v wine)"
export WINEPREFIX="${WINEPREFIX:-$HOME/.cache/gamelink-wineprefix}"; mkdir -p "$WINEPREFIX"; chmod 700 "$WINEPREFIX"; SERVER="$(dirname "$WINE")/wineserver"; [ -x "$SERVER" ] || SERVER="$(command -v wineserver)"
UI_LOG=${UI_LOG:-}
wine() { env -i PATH=/usr/bin:/bin HOME="$HOME" WINEPREFIX="$WINEPREFIX" WINEDEBUG=-all DISPLAY=:96 GL_CHAT_EXE="Z:${b//\//\\}\\gl_fake_chat.exe" GL_FAKE_CHAT_LOG="Z:/tmp/gl-fake-chat.log" GAMELINK_PIPE='\\.\pipe\GLTest' GAMELINK_GUI_CONFIG="Z:${GUI_CFG//\//\\}" GL_UI_TEST_LOG="${UI_LOG:-}" "$WINE" "$@"; }
winet() { local t=$1; shift; timeout "$t" env -i PATH=/usr/bin:/bin HOME="$HOME" WINEPREFIX="$WINEPREFIX" WINEDEBUG=-all DISPLAY=:96 GL_NO_AUTOCHAT=1 GL_CHAT_EXE="Z:${b//\//\\}\\gl_fake_chat.exe" GL_FAKE_CHAT_LOG="Z:/tmp/gl-fake-chat.log" GAMELINK_PIPE='\\.\pipe\GLTest' GAMELINK_GUI_CONFIG="Z:${GUI_CFG//\//\\}" GL_UI_TEST_LOG="${UI_LOG:-}" "$WINE" "$@"; }   # like wine(), but usable with timeout
kill_wine() { env -i WINEPREFIX="$WINEPREFIX" "$SERVER" -k 2>/dev/null; env -i WINEPREFIX="$WINEPREFIX" "$SERVER" -w 2>/dev/null; }
rm -f /tmp/.X96-lock /tmp/.X11-unix/X96; (Xvfb :96 -screen 0 1280x900x24 >/dev/null 2>&1 </dev/null &); sleep 2
fail=0
echo "== C++ unit tests (Windows builds under Wine)"
for t in invite_test identity_test vlan_test firewall_test update_test games_test compat_test lan_test; do
  args=""; case $t in update_test) args=pkg/update/testdata/vectors.json;; lan_test) args=pkg/lan/testdata/vectors.json;; invite_test) args=pkg/invite/testdata/vectors.json;; esac
  log="/tmp/gl-wine-$t.log"; rc=0
  timeout 120 env -i PATH=/usr/bin:/bin HOME="$HOME" WINEPREFIX="$WINEPREFIX" WINEDEBUG=-all DISPLAY=:96 "$WINE" "$b/$t.exe" $args >"$log" 2>&1 </dev/null || rc=$?
  out=$(tr -d '\r' <"$log" | grep -E "checks|FAIL" | tail -3 || true)
  echo "$t (exit $rc): $out"
  if [ "$rc" -ne 0 ] || ! echo "$out" | grep -q " 0 failed"; then
    echo "--- $t diagnostic output ---"; tail -n 80 "$log"; echo "--- end $t diagnostic output ---"
    fail=1
  fi
done
echo "== native window scenarios (fake service)"
GUI_CFG=/tmp/gl-gui-test.json; UI_LOG=/tmp/gl-gamelink-uitest.log
rm -f /tmp/gl-fake-chat.log "$UI_LOG"
echo '{"servers":["relay.example.ir:8443"],"name":"Alice","tcpRelay":"auto","autoPlay":false}' > "$GUI_CFG"; kill_wine
(wine "$b/gl_fake_service.exe" >/dev/null 2>&1 </dev/null &); sleep 4
rc=0; winet 150 "$b/gamelink_uitest.exe" >"$UI_LOG" 2>&1 </dev/null || rc=$?
out=$(tr -d '\r' <"$UI_LOG" | grep -E "FAIL|checks|CRASH" || true)
echo "gamelink_uitest (exit $rc): $out"
if [ "$rc" -ne 0 ] || ! echo "$out" | grep -q " 0 failed"; then
  echo "--- native window diagnostic output ---"; tail -n 120 "$UI_LOG"; echo "--- end native window diagnostic output ---"
  [ -f /tmp/gl-fake-chat.log ] && { echo "--- fake chat log ---"; tail -n 60 /tmp/gl-fake-chat.log; echo "--- end fake chat log ---"; }
  fail=1
fi
kill_wine; pkill -x Xvfb; exit $fail
