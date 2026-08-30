# toolchain-riscv.cmake — RISC-V 交叉编译入口
#
# 该文件不再硬编码 SpacemiT 工具链，而是根据 BOARD 变量加载
# boards/<BOARD>.cmake 中的板级配置。
#
# 用法：
#   cmake -B build_riscv -DCMAKE_TOOLCHAIN_FILE=toolchain-riscv.cmake -DBOARD=spacemit_x60
#   cmake -B build_riscv -DCMAKE_TOOLCHAIN_FILE=toolchain-riscv.cmake -DBOARD=generic_riscv
#
# 未指定 BOARD 时，为兼容旧流程，默认使用 spacemit_x60。

# ---------------------------------------------------------------------------
# 1. 确定 BOARD 并定位 profile 文件
# ---------------------------------------------------------------------------
if(NOT DEFINED BOARD)
    set(BOARD "spacemit_x60" CACHE STRING "目标 RISC-V 板卡")
    message(STATUS "[Toolchain] 未指定 BOARD，默认使用 spacemit_x60（兼容旧流程）")
else()
    set(BOARD "${BOARD}" CACHE STRING "目标 RISC-V 板卡" FORCE)
endif()

# 工具链文件被加载时 CMAKE_CURRENT_LIST_DIR 指向本文件所在目录
set(BOARD_PROFILE "${CMAKE_CURRENT_LIST_DIR}/boards/${BOARD}.cmake")
if(NOT EXISTS "${BOARD_PROFILE}")
    message(FATAL_ERROR "[Toolchain] 未知 BOARD=${BOARD}，找不到 profile: ${BOARD_PROFILE}\n"
                        "可用 BOARD: spacemit_x60, generic_riscv, generic_rvv_riscv")
endif()

# ---------------------------------------------------------------------------
# 2. 加载板级配置
# ---------------------------------------------------------------------------
include("${BOARD_PROFILE}")
