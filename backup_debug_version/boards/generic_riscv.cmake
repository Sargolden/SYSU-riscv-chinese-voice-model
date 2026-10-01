# boards/generic_riscv.cmake — 通用 rv64gc RISC-V 板级配置
#
# 适用于：无 RVV、无 SpacemiT IME、无其他专有 NPU 的普通 RISC-V 64 位板卡。
# 例如：早期 VisionFive 2、HiFive Unmatched、Allwinner D1（注意 D1 为 rv64imafdc）等。
#
# 用法：cmake -B build ... -DBOARD=generic_riscv
# 该文件被根 CMakeLists.txt 在检测到 RISC-V 目标时引入。

set(BOARD_NAME "generic_riscv" CACHE STRING "目标板卡" FORCE)
set(BOARD_DISPLAY_NAME "Generic RISC-V (rv64gc, no accelerator)" CACHE STRING "" FORCE)

# ---------------------------------------------------------------------------
# 1. 工具链与基础 RISC-V 扩展
# ---------------------------------------------------------------------------
# 工具链根目录可通过 -DTOOLCHAIN_ROOT=/path 覆盖。
if(NOT DEFINED TOOLCHAIN_ROOT)
    set(TOOLCHAIN_ROOT "/opt/riscv" CACHE PATH "RISC-V 工具链根目录")
endif()
if(NOT DEFINED BOARD_TOOLCHAIN_PREFIX)
    # /opt/riscv 下常见 buildroot 工具链前缀
    set(BOARD_TOOLCHAIN_PREFIX "riscv64-buildroot-linux-gnu" CACHE STRING "工具链前缀")
endif()

# 保守扩展集：rv64gc + lp64d，不启用 RVV/Zfh 等可选扩展
if(NOT DEFINED BOARD_MARCH)
    set(BOARD_MARCH "rv64gc" CACHE STRING "目标 RISC-V 扩展集")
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

# generic 板卡可能不需要 sysroot，但如果存在则自动使用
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
set(BOARD_ENABLE_RVV OFF CACHE BOOL "禁用 RISC-V Vector" FORCE)
set(BOARD_ENABLE_RV_ZFH OFF CACHE BOOL "禁用 RISC-V Zfh" FORCE)
set(BOARD_ENABLE_RV_ZICBOP OFF CACHE BOOL "禁用 RISC-V Zicbop" FORCE)
set(BOARD_ENABLE_RV_ZIHINTPAUSE OFF CACHE BOOL "禁用 RISC-V Zihintpause" FORCE)

set(BOARD_GGML_CPU_EXTRA_MARCH "" CACHE STRING "ggml-cpu 额外 march 后缀" FORCE)

message(STATUS "[Board] ${BOARD_DISPLAY_NAME}")
message(STATUS "[Board] TOOLCHAIN_ROOT=${TOOLCHAIN_ROOT}")
message(STATUS "[Board] march=${BOARD_MARCH} mabi=${BOARD_MABI}")
message(STATUS "[Board] 纯 CPU 后端，无硬件加速")
