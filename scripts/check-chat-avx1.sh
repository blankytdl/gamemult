#!/usr/bin/env bash
# Strict AVX1 gate for the actual chat executable and its statically linked Opus objects.
# libvpx is checked separately while its MSVC object files still exist.
set -euo pipefail

check_obj_dir() {
  local dir="$1"
  [ -d "$dir" ] || { echo "ERROR: object directory is missing: $dir" >&2; exit 1; }
  local count=0 obj
  while IFS= read -r -d '' obj; do
    scripts/check-cpu-features.sh "$obj" --strict
    count=$((count + 1))
  done < <(find "$dir" -type f -name '*.obj' -print0)
  [ "$count" -gt 0 ] || { echo "ERROR: no object files found in $dir" >&2; exit 1; }
  echo "Checked $count AVX1-safe object files in $dir"
}

check_obj_dir "build/chat-obj/CMakeFiles/gamelink-chat.dir"
check_obj_dir "opus-build/CMakeFiles/opus.dir"
