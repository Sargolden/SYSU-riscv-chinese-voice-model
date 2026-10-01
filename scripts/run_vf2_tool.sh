#!/usr/bin/env bash
set -euo pipefail
# Place this script in <deployment>/scripts and binaries in <deployment>.
root="$(cd "$(dirname "$0")/.." && pwd)"
cd "$root"
tool="${1:-}"
case "$tool" in
  vad_probe|vad_capture|voice_bot) shift ;;
  *) echo 'Usage: bash scripts/run_vf2_tool.sh vad_probe|vad_capture|voice_bot [arguments...]' >&2; exit 1 ;;
esac
[[ -f "$root/$tool" ]] || { echo "Missing executable: $root/$tool" >&2; exit 2; }
# Existing private glibc is NOT guessed or replaced. Copy exact verified paths from old run.sh.
if [[ -n "${VF2_LOADER:-}" ]]; then
  [[ "$VF2_LOADER" = /* && -x "$VF2_LOADER" ]] || { echo 'VF2_LOADER must be an executable absolute path' >&2; exit 2; }
  [[ -n "${VF2_LIBRARY_PATH:-}" ]] || { echo 'Set VF2_LIBRARY_PATH to the verified private runtime library directories' >&2; exit 2; }
  exec "$VF2_LOADER" --library-path "$VF2_LIBRARY_PATH" "$root/$tool" "$@"
fi
if [[ -n "${VF2_LIBRARY_PATH:-}" ]]; then
  echo 'VF2_LIBRARY_PATH requires VF2_LOADER; do not mix private libc with the system loader' >&2
  exit 2
fi
exec "$root/$tool" "$@"
