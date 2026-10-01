#!/usr/bin/env bash
set -u
# Read-only environment report. Redirect stdout/stderr to a file for sharing.
for command in 'uname -a' 'cat /proc/cpuinfo' 'cat /proc/asound/cards' 'arecord -l' 'aplay -l' 'ldd --version'; do
  printf '\n### %s\n' "$command"
  bash -c "$command" || true
done
printf '\n### Working directory\n'
pwd
printf '\n### Model hash (pass actual model as first argument)\n'
if [[ -n "${1:-}" ]]; then sha256sum -- "$1"; else echo 'model path not supplied'; fi
