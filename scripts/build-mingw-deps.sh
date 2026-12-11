#!/usr/bin/env bash
# Builds the Windows dependencies with MinGW-w64 on Linux: static OpenSSL, protobuf and the patched, pinned GameNetworkingSockets.
#   scripts/build-mingw-deps.sh [prefix]     (default /opt/mingw-deps; needs: g++-mingw-w64-x86-64 cmake ninja-build protobuf-compiler curl patch git make perl)
set -euo pipefail
cd "$(dirname "$0")/.."; ROOT="$PWD"; PFX="${1:-/opt/mingw-deps}"; W="${TMPDIR:-/tmp}/gl-mingw-deps"; mkdir -p "$W" "$PFX"
OPENSSL=3.0.15; PROTOBUF_TAG=v21.12; GNS_SHA=d534c19aa760df3fb75fd20db13ba1932b8a5463; VJSON_SHA=2533ddd055e2cd61d44a5e6b8743acb9a33bfd5c
export GL_MINGW_PREFIX="$PFX"
# GNS's CMake asks for "Iphlpapi" (capital I); MinGW's file is lowercase and Linux file systems are case-sensitive.
L=/usr/x86_64-w64-mingw32/lib; [ -e "$L/libIphlpapi.a" ] || ln -s "$L/libiphlpapi.a" "$L/libIphlpapi.a" 2>/dev/null || sudo ln -s "$L/libiphlpapi.a" "$L/libIphlpapi.a"
if [ ! -f "$PFX/lib/libcrypto.a" ]; then
  curl -fsSL -o "$W/openssl.tgz" "https://codeload.github.com/openssl/openssl/tar.gz/refs/tags/openssl-$OPENSSL"; tar xzf "$W/openssl.tgz" -C "$W"
  (cd "$W/openssl-openssl-$OPENSSL" && ./Configure mingw64 no-shared no-tests --cross-compile-prefix=x86_64-w64-mingw32- --prefix="$PFX" --libdir=lib -O2 && make -j"$(nproc)" build_libs && make install_dev)
fi
if [ ! -f "$PFX/lib/libprotobuf.a" ]; then
  curl -fsSL -o "$W/protobuf.tgz" "https://codeload.github.com/protocolbuffers/protobuf/tar.gz/refs/tags/$PROTOBUF_TAG"; tar xzf "$W/protobuf.tgz" -C "$W"
  cmake -G Ninja -S "$W"/protobuf-*/cmake -B "$W/pb-build" -DCMAKE_TOOLCHAIN_FILE="$ROOT/cmake/mingw-w64-x86_64.cmake" -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$PFX" -Dprotobuf_BUILD_TESTS=OFF -Dprotobuf_BUILD_PROTOC_BINARIES=OFF -DCMAKE_C_COMPILER_LAUNCHER=sccache -DCMAKE_CXX_COMPILER_LAUNCHER=sccache -Dprotobuf_BUILD_SHARED_LIBS=OFF -Dprotobuf_MSVC_STATIC_RUNTIME=OFF -Dprotobuf_WITH_ZLIB=OFF -Dprotobuf_BUILD_LIBPROTOC=OFF
  cmake --build "$W/pb-build" && cmake --install "$W/pb-build"
fi
if [ ! -f "$PFX/lib/libGameNetworkingSockets_s.a" ]; then
  rm -rf "$W/gns"; git clone -q https://github.com/ValveSoftware/GameNetworkingSockets.git "$W/gns"; git -C "$W/gns" checkout -q "$GNS_SHA"
  git clone -q https://github.com/zpostfacto/vjson.git "$W/gns/src/external/vjson"; git -C "$W/gns/src/external/vjson" checkout -q "$VJSON_SHA"
  patch -p1 -s -d "$W/gns" < third_party/patches/0001-require-trusted-certs.patch
  cmake -G Ninja -S "$W/gns" -B "$W/gns-build" -DCMAKE_TOOLCHAIN_FILE="$ROOT/cmake/mingw-w64-x86_64.cmake" -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$PFX" \
    -DCMAKE_C_COMPILER_LAUNCHER=sccache -DCMAKE_CXX_COMPILER_LAUNCHER=sccache -DBUILD_EXAMPLES=OFF -DBUILD_TESTS=OFF -DBUILD_TOOLS=OFF -DENABLE_ICE=ON -DUSE_CRYPTO=OpenSSL -DBUILD_STATIC_LIB=ON -DBUILD_SHARED_LIB=OFF -DProtobuf_USE_STATIC_LIBS=ON -DProtobuf_PROTOC_EXECUTABLE="$(command -v protoc)" \
    "-DCMAKE_CXX_FLAGS=-DSTEAMNETWORKINGSOCKETS_ALLOW_DYNAMIC_SELFSIGNED_CERTS -mavx"
  cmake --build "$W/gns-build" && cmake --install "$W/gns-build"
fi
[ -f "$PFX/lib/libvpx.a" ] || echo "NOTE: libvpx (screen share) is not in $PFX yet: run scripts/build-libvpx.sh $PFX (set VPX_SHA256, see the script header)"
echo "dependencies ready in $PFX"
