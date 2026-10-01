# boards/generic_rvv_riscv.cmake — 带 RVV 1.0 的通用 RISC-V 板级配置
#
# 适用于：支持 RISC-V Vector 1.0 和 Zfh，但没有 SpacemiT IME/ORT 的板卡。
# 例如：部分基于 T-Head C906V/C908、SiFive P550/P650 或 Kendryte K230 的板卡。
#
# 用法：cmake -B build ... -DBOARD=generic_rvv_riscv
#
# 注意：若目标芯片仅支持 RVV 0.7.1（如 T-Head C906 early），请改用 generic_riscv
# 或新建 board profile（RVV 0.7.1 与 1.0 不兼容，不能统一开 -march=rv64gcv）。

set(BOARD_NAME "generic_rvv_riscv" CACHE STRING "目标板卡" FORCE)
set(BOARD_DISPLAY_NAME "Generic RISC-V with RVV 1.0 + Zfh" CACHE STRING "" FORCE)

# ---------------------------------------------------------------------------
# 1. 工具链与基础 RISC-V 扩展
# ---------------------------------------------------------------------------
if(NOT DEFINED TOOLCHAIN_ROOT)
    set(TOOLCHAIN_ROOT "/opt/riscv" CACHE PATH "RISC-V 工具链根目录")
endif()
if(NOT DEFINED BOARD_TOOLCHAIN_PREFIX)
    # /opt/riscv 下常见 buildroot 工具链前缀
    set(BOARD_TOOLCHAIN_PREFIX "riscv64-buildroot-linux-gnu" CACHE STRING "工具链前缀")
endif()

# RVV 1.0 + 半精度浮点向量
if(NOT DEFINED BOARD_MARCH)
    set(BOARD_MARCH "rv64gcv_zvfh" CACHE STRING "目标 RISC-V 扩展集")
endif()
if(NOT DEFINED BOARD_MABI)
    set(BOARD_MABI "lp64d" CACHE STRING "目标 RISC-V ABI")
endif()

set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR riscv64)
set(CMAKE_C_COMPILER   "${TOOLCHAIN_ROOT}/bin/${BOARD_TOOLCHAIN_PREFIX}-gcc" CACHE FILEPATH "" FORCE)
set(CMAKE_CXX_COMPILER "${TOOLCHAIN_ROOT}/bin/${BOARD_TOOLCHAIN_PREFIX}-g++" CACHE FILEPATH "" FORCE)
set(CMAKE_AR           "${TOOLCHAIN_ROOT}/bin/${BOARD_TOOLCHAIN_PREFIX}-ar" CACHE FILEPATH "" FORCE)
set(CMAKE_RANLIB       "${TOOLCHAIN_ROOT}/bin/${BOARD_TOOLCHAIN_PREFIX}-ranlib" CACHE FILEPATH "" FORCE)
set(CMAKE_STRIP        "${TOOLCHAIN_ROOT}/bin/${BOARD_TOOLCHAIN_PREFIX}-strip" CACHE FILEPATH "" FORCE)

if(EXISTS "${TOOLCHAIN_ROOT}/sysroot")
    set(CMAKE_SYSROOT "${TOOLCHAIN_ROOT}/sysroot" CACHE PATH "" FORCE)
    set(CMAKE_FIND_ROOT_PATH "${CMAKE_SYSROOT}" CACHE PATH "" FORCE)
    set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY CACHE STRING "" FORCE)
    set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY CACHE STRING "" FORCE)
else()
    set(CMAKE_FIND_ROOT_PATH "${TOOLCHAIN_ROOT}" CACHE PATH "" FORCE)
    set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY BOTH CACHE STRING "" FORCE)
    set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE BOTH CACHE STRING "" FORCE)
endif()
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER CACHE STRING "" FORCE)

set(CMAKE_C_FLAGS_INIT   "-march=${BOARD_MARCH} -mabi=${BOARD_MABI}" CACHE STRING "" FORCE)
set(CMAKE_CXX_FLAGS_INIT "-march=${BOARD_MARCH} -mabi=${BOARD_MABI}" CACHE STRING "" FORCE)

# ---------------------------------------------------------------------------
# 2. 计算后端开关
# ---------------------------------------------------------------------------
set(BOARD_ENABLE_SPACEMIT_IME OFF CACHE BOOL "禁用 SpacemiT IME" FORCE)
set(BOARD_ENABLE_SPACEMIT_ORT OFF CACHE BOOL "禁用 SpacemiT ORT" FORCE)
set(BOARD_ENABLE_RVV ON CACHE BOOL "启用 RISC-V Vector 扩展" FORCE)
set(BOARD_ENABLE_RV_ZFH ON CACHE BOOL "启用 RISC-V Zfh 扩展" FORCE)
set(BOARD_ENABLE_RV_ZICBOP OFF CACHE BOOL "禁用 RISC-V Zicbop" FORCE)
set(BOARD_ENABLE_RV_ZIHINTPAUSE ON CACHE BOOL "启用 RISC-V Zihintpause" FORCE)

set(BOARD_GGML_CPU_EXTRA_MARCH "" CACHE STRING "ggml-cpu 额外 march 后缀" FORCE)

message(STATUS "[Board] ${BOARD_DISPLAY_NAME}")
message(STATUS "[Board] TOOLCHAIN_ROOT=${TOOLCHAIN_ROOT}")
message(STATUS "[Board] march=${BOARD_MARCH} mabi=${BOARD_MABI}")
message(STATUS "[Board] RVV/Zfh enabled, no SpacemiT accelerator")
