#!/usr/bin/env bash
# Cross-builds all Windows executables on Linux with MinGW-w64 (no Windows machine needed).
#   scripts/build-windows-mingw.sh [version] [build-dir]    (dependencies first: scripts/build-mingw-deps.sh)
set -euo pipefail
cd "$(dirname "$0")/.."; ver="${1:-0.0.0-dev}"; b="${2:-build-mingw}"
cmake -G Ninja -S . -B "$b" -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64-x86_64.cmake -DCMAKE_BUILD_TYPE=Release -DGL_VERSION="$ver" -DProtobuf_USE_STATIC_LIBS=ON -DCMAKE_C_COMPILER_LAUNCHER=sccache -DCMAKE_CXX_COMPILER_LAUNCHER=sccache -DProtobuf_PROTOC_EXECUTABLE="$(command -v protoc)"
cmake --build "$b"
for f in gamelink gamelink-svc gl_ctl gamelink-overlay; do OBJDUMP=x86_64-w64-mingw32-objdump scripts/check-cpu-features.sh "$b/$f.exe" --strict; done   # nothing of ours may need more than AVX1
