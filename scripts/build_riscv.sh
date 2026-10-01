#!/bin/bash
set -e
cd "$(dirname "$0")/.."

# 默认板卡：spacemit_x60（兼容旧流程）
BOARD="${BOARD:-spacemit_x60}"
BUILD_DIR="${1:-build_riscv}"

echo "========================================"
echo " Board: ${BOARD}"
echo " Build dir: ${BUILD_DIR}"
echo "========================================"

cmake -B "$BUILD_DIR" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_TOOLCHAIN_FILE=toolchain-riscv.cmake \
    -DBOARD="${BOARD}"
cmake --build "$BUILD_DIR" -j$(nproc)

echo "Done. Binary: $BUILD_DIR/voice_bot"
echo ""
echo "提示: 运行时请确保 config/default.ini 与板卡匹配。"
echo "      SpacemiT X60 可执行: cp boards/spacemit_x60.ini config/default.ini"
echo "      通用 RISC-V 可执行: cp boards/generic_riscv.ini config/default.ini"
