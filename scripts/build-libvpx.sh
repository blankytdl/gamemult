#!/usr/bin/env bash
# Builds libvpx (VP8 screen-share codec) for Windows x86-64 as a STATIC library that runs on an AVX1-only CPU (Intel i5-3470 class).
#   scripts/build-libvpx.sh [prefix] [target]        default prefix /opt/mingw-deps, default target x86_64-win64-gcc
# Needs: curl, tar, make, perl, yasm or nasm, and either the MinGW-w64 cross compiler on Linux (g++-mingw-w64-x86-64) or an MSYS2/MinGW shell on Windows.
# Targets: x86_64-win64-gcc (MinGW, also used for the Wine test builds). For the MSVC chat build run this from an MSYS2 shell that has the MSVC
# environment loaded, with the target as the second argument (x86_64-win64-vs17) and yasm/nasm on PATH: the result is vpxmd.lib / vpxmt.lib,
# which CMake already looks for. TARGET in the environment is still accepted for old callers, but it is never passed on to configure/make.
# What "AVX1-safe" means here: AVX2 and AVX-512 code is NOT compiled in at all (--disable-avx2 --disable-avx512). With run-time CPU detection the
# library would still contain AVX2 functions that a static scan cannot tell apart from code that always runs, so they are removed instead.
# SSE2/SSSE3/SSE4.1 and AVX1 paths stay and are chosen at run time (--enable-runtime-cpu-detect); the generic C fallback is always there.
# Supply chain: the source tarball is checked against the hash pinned in scripts/libvpx.sha256 (VPX_SHA256 in the environment overrides it;
# GL_ALLOW_UNPINNED=1 builds an unpinned tarball and prints its hash). The pinned hash was recorded on first download (trust on first use): compare it with the libvpx release if you need more.
# Tested (WIP13): the MinGW-w64 cross build on Linux (x86_64-win64-gcc) completes and its own AVX1 check passes. NOT yet run: the MSVC target on Windows (the CI job does that).
set -euo pipefail
cd "$(dirname "$0")/.."; ROOT="$PWD"; PFX="${1:-/opt/mingw-deps}"; VPX_TARGET="${2:-${TARGET:-x86_64-win64-gcc}}"; W="${TMPDIR:-/tmp}/gl-libvpx"; mkdir -p "$W" "$PFX"
# The MSVC target runs msbuild, whose CL task builds a case-sensitive dictionary from the environment block and fails with
# MSB6001 "Invalid command line switch for CL.exe. ... Item has already been added. Key in dictionary: 'target'  Key being
# added: 'TARGET'" as soon as both spellings of the name reach it. libvpx's own build exports the lowercase 'target', so an
# inherited uppercase TARGET breaks the MSVC build on Windows. Keep our value in VPX_TARGET (not exported) and drop both
# spellings from the environment that configure/make inherit.
unset TARGET target
VPX_TAG="${VPX_TAG:-v1.14.1}"; VPX_SHA256="${VPX_SHA256:-}"
# the pinned hash lives in scripts/libvpx.sha256 ("<sha256>  <tag>" per line, '#' comments); VPX_SHA256 in the environment overrides it
# '|| true' below: a hash file with no pinned line yet must not kill the script silently (set -e + pipefail)
if [ -z "$VPX_SHA256" ] && [ -f "$ROOT/scripts/libvpx.sha256" ]; then VPX_SHA256="$( { grep -v '^#' "$ROOT/scripts/libvpx.sha256" || true; } | awk -v t="$VPX_TAG" '$2==t {print $1; exit}')"; fi
tarball="$W/libvpx-$VPX_TAG.tar.gz"
if [ ! -f "$tarball" ]; then curl -fsSL -o "$tarball" "https://codeload.github.com/webmproject/libvpx/tar.gz/refs/tags/$VPX_TAG"; fi
got="$(sha256sum "$tarball" | cut -d' ' -f1)"
if [ -n "$VPX_SHA256" ]; then
  [ "$got" = "$VPX_SHA256" ] || { echo "ERROR: libvpx $VPX_TAG tarball hash $got does not match VPX_SHA256" >&2; rm -f "$tarball"; exit 1; }
elif [ "${GL_ALLOW_UNPINNED:-0}" = 1 ]; then
  echo "WARNING: building an UNPINNED libvpx. tarball sha256 = $got" >&2
  echo "After checking it against the libvpx release, pin it by adding this line to scripts/libvpx.sha256:  $got  $VPX_TAG" >&2
else
  echo "ERROR: no pinned hash for libvpx $VPX_TAG (scripts/libvpx.sha256 or VPX_SHA256). The tarball hash is $got . Verify it, add \"$got  $VPX_TAG\" to scripts/libvpx.sha256, or re-run with GL_ALLOW_UNPINNED=1 to accept it knowingly." >&2; exit 1
fi
rm -rf "$W/src" "$W/build"; mkdir -p "$W/src" "$W/build"; tar xzf "$tarball" -C "$W/src" --strip-components=1
cross=""; case "$VPX_TARGET" in *-gcc) if [ "$(uname -s)" = Linux ]; then cross="x86_64-w64-mingw32-"; fi ;; esac
( cd "$W/build" && CROSS="$cross" "$W/src/configure" --target="$VPX_TARGET" --prefix="$PFX" \
    --enable-vp8 --disable-vp9 --enable-static --disable-shared --enable-runtime-cpu-detect \
    --disable-avx2 --disable-avx512 --disable-examples --disable-tools --disable-docs --disable-unit-tests --disable-install-docs --disable-install-bins \
  && make -j"$(nproc 2>/dev/null || echo 2)" && make install )
echo "libvpx $VPX_TAG installed in $PFX (target $VPX_TARGET)"
# AVX1 gate: any AVX2 / FMA / BMI / AVX-512 instruction in the produced static library fails the build. Function names are NOT trusted (GL_DISPATCH_ALLOW='^$').
lib="$(ls "$PFX"/lib/libvpx.a "$PFX"/lib/vpxmd.lib "$PFX"/lib/vpxmt.lib 2>/dev/null | head -1 || true)"
if [ -n "$lib" ]; then
  OD="${OBJDUMP:-${cross}objdump}"; command -v "$OD" >/dev/null 2>&1 || OD=objdump
  GL_DISPATCH_ALLOW='^$' OBJDUMP="$OD" scripts/check-cpu-features.sh "$lib" --strict && echo "AVX1 check passed for $lib"
else
  echo "WARNING: no libvpx library found in $PFX/lib to check" >&2
fi
