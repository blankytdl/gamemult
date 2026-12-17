#!/usr/bin/env bash
# Runs every Linux test of the chat/voice/share/overlay work. Needs: g++ (C++17), cmake, ninja, Qt 6 (Widgets + Multimedia), libopus-dev, libvpx-dev, libssl-dev.
#   scripts/run-linux-tests-wip12.sh            (sanitizers ON for the core tests: address + undefined)
#   SAN= scripts/run-linux-tests-wip12.sh       (no sanitizers, faster)
# Output: one line per program. Exit status is non-zero if any program failed. See docs/TESTING.md for the Windows / Wine / real-hardware parts.
set -u; cd "$(dirname "$0")/.."; SAN="${SAN--fsanitize=address,undefined}"; OUT="${OUT:-/tmp/gl-wip12-tests}"; mkdir -p "$OUT"; fail=0
read -r -a CXX_CMD <<< "${CXX:-g++}"
INC="-Itransport/include -Isocial/core -Icompat/include"; C=social/core; M=$C/media; T=$C/tests
NODE="$C/node.cpp $C/node_msg.cpp $C/node_files.cpp $C/transfer_queue.cpp $C/node_call.cpp $C/node_watch.cpp $C/node_net.cpp $C/netsync.cpp $C/netlog.cpp $C/netlog_crypto.cpp $C/node_cache.cpp $C/node_roompic.cpp $C/manifest.cpp $C/blobstore.cpp $C/transfer.cpp $C/proto.cpp $C/chatstore.cpp $C/service_link.cpp"
MEDIA="$M/mediacrypto.cpp $M/jitter.cpp $M/voiceengine.cpp $M/audiodsp.cpp $M/opuscodec.cpp $M/videocodec.cpp $M/videopacket.cpp"
LIB="transport/src/json.cpp transport/src/identity.cpp"; LL="-lvpx -lopus -lssl -lcrypto -lpthread"
run() {
  name=$1; shift
  if "${CXX_CMD[@]}" -std=c++17 -O1 -g $SAN -w $INC -o "$OUT/$name" "$@" $LL 2>"$OUT/$name.build"; then
    log="$OUT/$name.run"; rc=0
    timeout 280 "$OUT/$name" >"$log" 2>&1 || rc=$?
    res=$(grep -E "checks|passed" "$log" | tail -1 || true)
    if [ "$rc" -ne 0 ]; then
      [ -n "$res" ] && res="$res (exit $rc)" || res="NO RESULT LINE (exit $rc)"
      echo "--- $name output (exit $rc) ---"; tail -n 80 "$log"; echo "--- end $name output ---"
    elif [ -z "$res" ]; then
      res="NO RESULT LINE (exit 0)"
      echo "--- $name output ---"; tail -n 80 "$log"; echo "--- end $name output ---"
    fi
  else
    res="BUILD FAILED (see $OUT/$name.build)"
    echo "--- $name build errors ---"; tail -n 80 "$OUT/$name.build"; echo "--- end $name build errors ---"
  fi
  printf "%-22s %s\n" "$name" "$res"
  case "$res" in *" 0 failed"*) ;; *"checks, 0 failed"*) ;; *) fail=1;; esac
}
echo "== core (Qt-free)"
run media_test $T/media_test.cpp $M/jitter.cpp $M/mediacrypto.cpp
run audio_test $T/audio_test.cpp $M/audiodsp.cpp $M/opuscodec.cpp
run audioenhance_test $T/audioenhance_test.cpp $M/audioenhance.cpp
"${CXX_CMD[@]}" -std=c++17 -O1 -Isocial/core -o "$OUT/audioenhance_tune" social/core/tools/audioenhance_tune.cpp $M/audioenhance.cpp >"$OUT/tune.build" 2>&1 && echo "audioenhance_tune      BUILD OK" || { echo "audioenhance_tune      BUILD FAILED (see $OUT/tune.build)"; fail=1; }
run pcm_test $T/pcm_test.cpp $M/pcmconvert.cpp
run video_test $T/video_test.cpp $M/shareprofile.cpp $M/videocodec.cpp
run videopacket_test $T/videopacket_test.cpp $M/videopacket.cpp
run voice_test $T/voice_test.cpp $MEDIA
run share_test $T/share_test.cpp $M/sharesender.cpp $M/shareprofile.cpp $MEDIA
run cache_test $T/cache_test.cpp $C/blobstore.cpp $C/manifest.cpp $LIB
run overlaydata_test $T/overlaydata_test.cpp $C/service_link.cpp transport/src/json.cpp
run call_test $T/call_test.cpp $NODE $MEDIA $LIB
run node_watch_test $T/node_watch_test.cpp $NODE $MEDIA $LIB
W=$C/watch
run netview_test gui/tests/netview_test.cpp $LIB
run serverid_test transport/tests/serverid_test.cpp transport/src/serverid.cpp transport/src/http.cpp $LIB
run netsync_test $T/netsync_test.cpp $C/netsync.cpp $C/netlog.cpp $C/netlog_crypto.cpp $LIB
run watch_test $W/tests/watch_test.cpp $W/watch_util.cpp $W/watch_proto.cpp $W/watch_server.cpp $W/watch_client.cpp $LIB
run watch_session_net_test $W/tests/watch_session_net_test.cpp $W/watch_util.cpp $W/watch_proto.cpp $W/watch_server.cpp $W/watch_client.cpp $W/watch_io.cpp $W/watch_session.cpp $W/player_mpv.cpp $W/player_vlc.cpp $W/player_launch.cpp $LIB
run cachenode_test $T/cachenode_test.cpp $NODE $MEDIA $LIB
run roompic_test $T/roompic_test.cpp $NODE $MEDIA $LIB
run settings_test $T/settings_test.cpp $C/settings_schema.cpp transport/src/json.cpp
run transfer_queue_test $T/transfer_queue_test.cpp $C/transfer_queue.cpp $C/settings_schema.cpp transport/src/json.cpp
python3 scripts/check-settings-keys.py || fail=1
echo "== watch together with REAL players (needs mpv and/or VLC installed: a player that is missing is reported as SKIPPED, never as passed)"
WSRC="$W/watch_util.cpp $W/watch_proto.cpp $W/watch_server.cpp $W/watch_client.cpp $W/watch_io.cpp $W/watch_session.cpp $W/player_mpv.cpp $W/player_vlc.cpp $W/player_launch.cpp"
if "${CXX_CMD[@]}" -std=c++17 -O1 -g -w $INC -o "$OUT/watch_player_test" $W/tests/watch_player_test.cpp $WSRC $LIB $LL 2>"$OUT/watch_player.build"; then
  python3 - "$OUT/watch_movie.wav" <<'PY'
import sys, wave
w = wave.open(sys.argv[1], 'wb'); w.setnchannels(1); w.setsampwidth(2); w.setframerate(8000); w.writeframes(b'\x00\x00' * 8000 * 400); w.close()
PY
  for p in mpv vlc; do
    if ! command -v $p >/dev/null 2>&1; then printf "%-22s SKIPPED (%s is not installed)\n" watch_player_$p $p; continue; fi
    if [ $p = vlc ] && [ "$(id -u)" = 0 ]; then printf "%-22s SKIPPED (VLC refuses to run as root)\n" watch_player_$p; continue; fi
    res=$(timeout 200 "$OUT/watch_player_test" $p "$OUT/watch_movie.wav" 2>&1 | grep -E "checks" | tail -1); [ -z "$res" ] && res="NO RESULT LINE"; printf "%-22s %s\n" watch_player_$p "$res"; case "$res" in *" 0 failed"*) ;; *) fail=1;; esac
  done
else echo "watch_player_test      BUILD FAILED (see $OUT/watch_player.build)"; fail=1; fi
python3 scripts/gen-syncplay-lua.py --check || fail=1
echo "== compatibility manager, endpoint manager, network check (Qt-free, WIP13)"
run compat_manage_test compat/tests/compat_manage_test.cpp compat/src/compat.cpp compat/src/compat_manage.cpp compat/src/gbe_interfaces.cpp $LIB
run endpoints_test transport/tests/endpoints_test.cpp transport/src/endpoints.cpp transport/src/netdiag.cpp transport/src/http.cpp $LIB
echo "== existing WIP11 suites (must stay green)"
run core_test $T/core_test.cpp $C/service_link.cpp $C/manifest.cpp $C/blobstore.cpp $C/transfer.cpp $C/proto.cpp $C/chatstore.cpp $LIB
run net_test $T/net_test.cpp $NODE $MEDIA $LIB
run tcp_test $T/tcp_test.cpp $C/tcp_transport.cpp $NODE $MEDIA $LIB
echo "== Qt (offscreen)"
B="$OUT/qt"; cmake -S social/ui -B "$B" -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCMAKE_C_COMPILER_LAUNCHER=sccache -DCMAKE_CXX_COMPILER_LAUNCHER=sccache >/dev/null && ninja -C "$B" >"$OUT/qt.build" 2>&1 || { echo "Qt BUILD FAILED (see $OUT/qt.build)"; fail=1; }
for t in nodebackend_test watchui_test voicebackend_test voiceui_test settingscentre_test cachebackend_test settingsbackend_test grouppic_test sharebackend_test shareui_test overlay_test shortcut_test; do
  [ -x "$B/$t" ] || { printf "%-22s MISSING\n" "$t"; fail=1; continue; }
  log="$OUT/$t.run"; rc=0
  QT_QPA_PLATFORM=offscreen timeout 280 "$B/$t" >"$log" 2>&1 || rc=$?
  res=$(grep -E "checks|passed" "$log" | tail -1 || true)
  if [ "$rc" -ne 0 ]; then
    [ -n "$res" ] && res="$res (exit $rc)" || res="NO RESULT LINE (exit $rc)"
    echo "--- $t output (exit $rc) ---"; tail -n 100 "$log"; echo "--- end $t output ---"
  elif [ -z "$res" ]; then
    res="NO RESULT LINE (exit 0)"
    echo "--- $t output ---"; tail -n 100 "$log"; echo "--- end $t output ---"
  fi
  printf "%-22s %s\n" "$t" "$res"
  case "$res" in *"0 failed"*) ;; *) fail=1;; esac
done
echo; [ $fail = 0 ] && echo "ALL GREEN" || echo "FAILURES PRESENT"; exit $fail
