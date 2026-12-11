#!/usr/bin/env bash
# LIVE check that the pinned GBE (Goldberg fork) really carries a Steam game's multiplayer networking: two separate processes, two different
# Steam identities, lobby create/list/join/data + Steam networking messages + P2P sockets, all through the REAL emulator library (Linux build).
# Needs: g++ (C++17), curl, tar, network access to github.com. Takes about a minute (85 MB download). Exit 0 = every step passed on both sides.
# It is a stand-in "game" written against the Steamworks SDK headers that ship in the GBE source tree, NOT a real commercial game.
set -euo pipefail
TAG="release-2026_09_27"; LINUX_SHA="f3e08366fb8052e55d9ca29ef5bb1f80afb66d59e96879e5900aac8a6d86c7b9"
HERE="$(cd "$(dirname "$0")" && pwd)"; W="${GBE_LIVE_DIR:-$(mktemp -d)}"; mkdir -p "$W"; cd "$W"
read -r -a CXX_CMD <<< "${CXX:-g++}"
[ -f emu.tar.bz2 ] || curl -fsSL -o emu.tar.bz2 "https://github.com/Detanup01/gbe_fork/releases/download/$TAG/emu-linux-release.tar.bz2"
echo "$LINUX_SHA  emu.tar.bz2" | sha256sum -c -
[ -d emu ] || { mkdir emu && tar xjf emu.tar.bz2 -C emu; }
[ -d src ] || { curl -fsSL -o src.tgz "https://codeload.github.com/Detanup01/gbe_fork/tar.gz/refs/tags/$TAG" && mkdir src && tar xzf src.tgz -C src --strip-components=1; }   # only sdk/ headers are used (GitHub's generated archive has no pinned hash)
SDK="$W/src/sdk"
for r in A B; do rm -rf "inst$r"; mkdir -p "inst$r/steam_settings" "home$r/GSE Saves/settings"; cp emu/release/regular/x64/libsteam_api.so "inst$r/"; echo 480 | tee "inst$r/steam_appid.txt" > "inst$r/steam_settings/steam_appid.txt"; done
# per-instance identity in the LOCAL steam_settings folder next to the library, exactly where GameLink writes it. IDs must be valid Steam64 account IDs or the emu ignores them.
printf '[user::general]\naccount_name=HostPlayer\naccount_steamid=76561197960287931\nlanguage=english\n' > instA/steam_settings/configs.user.ini
printf '[user::general]\naccount_name=ClientPlayer\naccount_steamid=76561197960287932\nlanguage=english\n' > instB/steam_settings/configs.user.ini
"${CXX_CMD[@]}" -std=c++17 -O1 -w -I"$SDK" -I"$SDK/steam" -o instA/game "$HERE/gbe_live_game.cpp" -LinstA -lsteam_api -Wl,-rpath,'$ORIGIN'; cp instA/game instB/game
(cd instA && XDG_DATA_HOME="$W/homeA" timeout 120 ./game host > "$W/host.log" 2>&1) & hp=$!
sleep 3; rc=0; (cd instB && XDG_DATA_HOME="$W/homeB" timeout 100 ./game client > "$W/client.log" 2>&1) || rc=1; wait $hp || rc=1
echo "--- host"; cat host.log; echo "--- client"; cat client.log; [ $rc = 0 ] && echo "GBE LIVE TEST: PASS" || { echo "GBE LIVE TEST: FAIL"; exit 1; }
