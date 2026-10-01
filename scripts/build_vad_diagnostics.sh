#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
target="${1:-vf2}"
build_dir="${2:-build_vad_${target}}"
case "$target" in
  vf2)
    cmake -S . -B "$build_dir" -DCMAKE_BUILD_TYPE=Release \
      -DVAD_DIAGNOSTICS_ONLY=ON -DCMAKE_TOOLCHAIN_FILE=toolchain-riscv.cmake \
      -DBOARD=generic_riscv "${@:3}"
    ;;
  x86)
    cmake -S . -B "$build_dir" -DCMAKE_BUILD_TYPE=Release -DVAD_DIAGNOSTICS_ONLY=ON "${@:3}"
    ;;
  *) echo 'Usage: bash scripts/build_vad_diagnostics.sh vf2|x86 [build_dir] [cmake options...]' >&2; exit 1 ;;
esac
cmake --build "$build_dir" --target vad_probe -j "${JOBS:-2}"
# File-only configurations intentionally do not have a capture target.
if grep -q '^VAD_BUILD_CAPTURE:BOOL=ON$' "$build_dir/CMakeCache.txt" &&
   [[ "$(uname -s)" == Linux ]]; then
  cmake --build "$build_dir" --target vad_capture -j "${JOBS:-2}"
fi
