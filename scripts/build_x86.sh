#!/bin/bash
set -e
cd "$(dirname "$0")/.."
BUILD_DIR="${1:-build}"
cmake -B "$BUILD_DIR" -DCMAKE_BUILD_TYPE=Release
cmake --build "$BUILD_DIR" -j$(nproc)
echo "Done. Binary: $BUILD_DIR/voice_bot"
