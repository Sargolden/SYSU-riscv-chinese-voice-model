#!/bin/bash
set -e
cd "$(dirname "$0")/.."
BUILD_DIR="${1:-build_riscv}"
cmake -B "$BUILD_DIR" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_TOOLCHAIN_FILE=toolchain-riscv.cmake
cmake --build "$BUILD_DIR" -j$(nproc)
echo "Done. Binary: $BUILD_DIR/voice_bot"
