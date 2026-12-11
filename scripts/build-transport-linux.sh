#!/usr/bin/env bash
# Builds patched GameNetworkingSockets (GameLink CA trust only, no Valve key, ICE on)
# and the auth test helper, then runs the Go integration tests. Linux dev/CI only.
# Usage: scripts/build-transport-linux.sh /path/to/GameNetworkingSockets-checkout
set -euo pipefail
GNS="${1:?path to GameNetworkingSockets checkout}"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
read -r -a CXX_CMD <<< "${CXX:-g++}"
[ -f "$GNS/src/external/vjson/vjson.cpp" ] || git clone --depth 1 https://github.com/zpostfacto/vjson.git "$GNS/src/external/vjson"
patch -p1 -N -d "$GNS" < "$ROOT/third_party/patches/0001-require-trusted-certs.patch" || true
B="$ROOT/build/gns"; mkdir -p "$B"
cmake -G Ninja -S "$GNS" -B "$B" -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER_LAUNCHER=sccache -DCMAKE_CXX_COMPILER_LAUNCHER=sccache -DBUILD_EXAMPLES=OFF -DBUILD_TESTS=OFF \
  -DBUILD_TOOLS=OFF -DENABLE_ICE=ON -DUSE_CRYPTO=OpenSSL -DBUILD_STATIC_LIB=ON -DBUILD_SHARED_LIB=OFF \
  -DCMAKE_CXX_FLAGS="-DSTEAMNETWORKINGSOCKETS_ALLOW_DYNAMIC_SELFSIGNED_CERTS"
ninja -C "$B"
"${CXX_CMD[@]}" -std=c++17 -O1 -o "$B/gl_auth_helper" "$ROOT/transport/tests/gl_auth_helper.cpp" \
  -I"$GNS/include" -DSTEAMNETWORKINGSOCKETS_STATIC_LINK "$B/src/libGameNetworkingSockets_s.a" \
  $(pkg-config --libs protobuf openssl) -lpthread
"${CXX_CMD[@]}" -std=c++17 -O1 -o "$B/gl_peer" "$ROOT/transport/tests/gl_peer.cpp" "$ROOT/transport/src/transport.cpp" "$ROOT/transport/src/identity.cpp" \
  "$ROOT/transport/src/http.cpp" "$ROOT/transport/src/json.cpp" "$ROOT/transport/src/tunnel.cpp" -I"$ROOT/transport/include" -I"$GNS/include" -DSTEAMNETWORKINGSOCKETS_STATIC_LINK \
  "$B/src/libGameNetworkingSockets_s.a" $(pkg-config --libs protobuf openssl) -lpthread
"${CXX_CMD[@]}" -std=c++17 -O1 -o "$B/gl_vlan_peer" "$ROOT/vlan/tests/gl_vlan_peer.cpp" "$ROOT/core/src/engine.cpp" "$ROOT/transport/src/invite.cpp" "$ROOT/vlan/src/session.cpp" "$ROOT/vlan/src/vlan.cpp" "$ROOT/transport/src/transport.cpp" "$ROOT/transport/src/tunnel.cpp" \
  "$ROOT/transport/src/identity.cpp" "$ROOT/transport/src/http.cpp" "$ROOT/transport/src/json.cpp" -I"$ROOT/core/include" -I"$ROOT/vlan/include" -I"$ROOT/transport/include" -I"$GNS/include" \
  -DSTEAMNETWORKINGSOCKETS_STATIC_LINK "$B/src/libGameNetworkingSockets_s.a" $(pkg-config --libs protobuf openssl) -lpthread
"${CXX_CMD[@]}" -std=c++17 -O1 -g -fsanitize=address,undefined -o "$B/invite_test" "$ROOT/transport/tests/invite_test.cpp" "$ROOT/transport/src/invite.cpp" "$ROOT/transport/src/identity.cpp" "$ROOT/transport/src/json.cpp" -I"$ROOT/transport/include" $(pkg-config --libs openssl)
"${CXX_CMD[@]}" -std=c++17 -O1 -o "$B/gl_svc_peer" "$ROOT/service/tests/gl_svc_peer.cpp" "$ROOT/service/src/service_core.cpp" \
  "$ROOT/compat/src/compat_manage.cpp" "$ROOT/transport/src/endpoints.cpp" "$ROOT/transport/src/extvlan.cpp" "$ROOT/transport/src/extvlan_invite.cpp" \
  "$ROOT/transport/src/serverid.cpp" "$ROOT/transport/src/netdiag.cpp" \
  "$ROOT/service/src/builtin_host.cpp" "$ROOT/service/src/upnp.cpp" "$ROOT/service/src/embedded_server.cpp" \
  "$ROOT/transport/src/lan.cpp" "$ROOT/service/src/games.cpp" "$ROOT/compat/src/compat.cpp" "$ROOT/compat/src/gbe_interfaces.cpp" \
  "$ROOT/vlan/src/firewall.cpp" "$ROOT/core/src/engine.cpp" "$ROOT/transport/src/invite.cpp" \
  "$ROOT/vlan/src/session.cpp" "$ROOT/vlan/src/vlan.cpp" "$ROOT/transport/src/transport.cpp" "$ROOT/transport/src/tunnel.cpp" \
  "$ROOT/transport/src/identity.cpp" "$ROOT/transport/src/http.cpp" "$ROOT/transport/src/json.cpp" -I"$ROOT/service/include" -I"$ROOT/compat/include" -I"$ROOT/core/include" -I"$ROOT/vlan/include" -I"$ROOT/transport/include" -I"$GNS/include" \
  -DSTEAMNETWORKINGSOCKETS_STATIC_LINK "$B/src/libGameNetworkingSockets_s.a" $(pkg-config --libs protobuf openssl) -lpthread
(cd "$ROOT" && "$B/invite_test" pkg/invite/testdata/vectors.json)
(cd "$ROOT/services/server" && GL_AUTH_HELPER="$B/gl_auth_helper" GL_PEER="$B/gl_peer" GL_VLAN_PEER="$B/gl_vlan_peer" GL_SVC_PEER="$B/gl_svc_peer" go test -count=1 -timeout 900s ./...)
