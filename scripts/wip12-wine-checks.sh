#!/usr/bin/env bash
# Supplemental (NOT real-Windows) checks: cross-builds the Windows test programs with MinGW and runs them under Wine + Xvfb.
# Needs: g++-mingw-w64-x86_64-posix, wine64, xvfb, and a static OpenSSL for MinGW in $MINGW_DEPS (see scripts/build-mingw-deps.sh).
#   native-window scenarios (6 tabs, Chat tab hosting a stand-in chat child process)   -> gamelink_uitest.exe
#   Windows GDI capture against a real (Xvfb) desktop and a window we create          -> capture_test.exe   (window pixels are reported as NOT verified under Wine)
set -eu; cd "$(dirname "$0")/.."; D="${MINGW_DEPS:-/opt/mingw-deps}"; B="${OUT:-/tmp/gl-wip12-wine}"; mkdir -p "$B"; CXX=x86_64-w64-mingw32-g++-posix; WINE=$(command -v wine64 || echo /usr/lib/wine/wine64); SERVER=$(dirname "$(readlink -f "$WINE")")/wineserver; [ -x "$SERVER" ] || SERVER=$(command -v wineserver)
{ printf 'static const char kPinnedKeys[] = R"GLKEYS(\n'; cat gui/pinned_keys.txt; printf ')GLKEYS";\n'; } > "$B/pinned_keys.inc"
CF="-std=c++17 -O1 -municode -DGL_UI_TEST -DGL_VERSION_STRING=\"0.0.0\" -Igui -I$B -Itransport/include -I$D/include"
x86_64-w64-mingw32-windres -I gui gui/gamelink.rc -O coff -o "$B/rc.o"
for f in gui/gamelink_gui.cpp gui/update_client_win.cpp transport/src/json.cpp transport/src/update.cpp transport/src/identity.cpp; do $CXX $CF -c $f -o "$B/$(basename $f .cpp).o"; done
$CXX -static "$B"/gamelink_gui.o "$B"/update_client_win.o "$B"/json.o "$B"/update.o "$B"/identity.o "$B"/rc.o -o "$B/gamelink_uitest.exe" -municode -mconsole -L$D/lib -lssl -lcrypto -lcomctl32 -lcomdlg32 -lshell32 -lole32 -lwinhttp -luser32 -lgdi32 -ladvapi32 -lcrypt32 -lws2_32
$CXX -std=c++17 -O1 -municode -Itransport/include gui/tests/fake_service.cpp transport/src/json.cpp -o "$B/gl_fake_service.exe" -mconsole -static -ladvapi32 -lws2_32
$CXX -std=c++17 -O1 -municode gui/tests/fake_chat.cpp -o "$B/gl_fake_chat.exe" -mwindows -static
$CXX -std=c++17 -O1 -municode gui/tests/fake_game.cpp -o "$B/gl_fake_game.exe" -mwindows -static
$CXX -std=c++17 -O1 -static -o "$B/capture_test.exe" social/core/tests/capture_test.cpp social/core/media/capture_win.cpp -luser32 -lgdi32
export WINEPREFIX="${WINEPREFIX:-/tmp/gl-wineprefix}"; rm -f /tmp/.X96-lock; (Xvfb :96 -screen 0 1280x900x24 >/dev/null 2>&1 </dev/null &); sleep 3
E="env -i PATH=/usr/bin:/bin HOME=$HOME WINEPREFIX=$WINEPREFIX WINEDEBUG=-all DISPLAY=:96"
echo '{"servers":["relay.example.ir:8443"],"name":"Alice","tcpRelay":"auto","autoPlay":false}' > /tmp/gl-gui-test.json; rm -f /tmp/gl-fake-chat.log /tmp/uitest.log
$E $SERVER -k 2>/dev/null || true
(timeout 120 $E GAMELINK_PIPE='\\.\pipe\GLTest' $WINE "$B/gl_fake_service.exe" >/dev/null 2>&1 </dev/null &); sleep 12
timeout 250 $E GL_NO_AUTOCHAT=1 ${GL_SHOT_DIR:+GL_SHOT_DIR=$GL_SHOT_DIR} GAMELINK_PIPE='\\.\pipe\GLTest' GAMELINK_GUI_CONFIG=Z:/tmp/gl-gui-test.json GL_UI_TEST_LOG=/tmp/uitest.log GL_CHAT_EXE="Z:${B}/gl_fake_chat.exe" GL_FAKE_GAME_EXE="Z:${B}/gl_fake_game.exe" GL_FAKE_GAME_LOG=Z:/tmp/gl-fake-game.log GL_FAKE_CHAT_LOG=Z:/tmp/gl-fake-chat.log $WINE "$B/gamelink_uitest.exe" >/tmp/uitest.out 2>&1 </dev/null || true
echo "== native-window scenarios (Wine):"; tr -d '\r' < /tmp/uitest.log | grep -E "FAIL|checks" | tail -5
$E $SERVER -k 2>/dev/null || true
echo "== GDI capture (Wine):"; timeout 150 $E $WINE "$B/capture_test.exe" 2>&1 | tr -d '\r' | tail -6
$E $SERVER -k 2>/dev/null || true; pkill -x Xvfb || true
