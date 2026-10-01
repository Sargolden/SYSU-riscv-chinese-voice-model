#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p build_checks
"${CXX:-g++}" -std=c++17 -Wall -Wextra -Werror -Iinclude tests/test_wav_io.cpp -o build_checks/test_wav_io
python3 tests/check_wav_cases.py build_checks/test_wav_io
"${CXX:-g++}" -std=c++17 -Iinclude -Ithird_party/miniaudio tests/test_capture_ring.cpp -pthread -ldl -lm -o build_checks/test_capture_ring
build_checks/test_capture_ring
"${CXX:-g++}" -std=c++17 -Wall -Wextra -Werror -Iinclude -Ithird_party/sherpa-onnx \
  src/SileroVAD.cpp tools/vad_probe.cpp tests/fake_vad_api.cpp -o build_checks/test_probe_fake
python3 tests/check_probe_errors.py build_checks/test_probe_fake
bash -n scripts/build_vad_diagnostics.sh scripts/run_vf2_tool.sh scripts/collect_vf2_info.sh
