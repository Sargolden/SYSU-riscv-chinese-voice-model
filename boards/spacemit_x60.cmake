# boards/spacemit_x60.cmake — SpacemiT X60 (MilkV Jupiter M1 / BianbuOS) 板级配置
#
# 用法：cmake -B build ... -DBOARD=spacemit_x60
# 该文件被根 CMakeLists.txt 在检测到 RISC-V 目标时引入。

set(BOARD_NAME "spacemit_x60" CACHE STRING "目标板卡" FORCE)
set(BOARD_DISPLAY_NAME "SpacemiT X60 (MilkV Jupiter M1)" CACHE STRING "" FORCE)

# ---------------------------------------------------------------------------
# 1. 工具链与基础 RISC-V 扩展
# ---------------------------------------------------------------------------
# 工具链根目录可通过 -DTOOLCHAIN_ROOT=/path 覆盖，默认保持 /opt/spacemit 兼容旧流程
if(NOT DEFINED TOOLCHAIN_ROOT)
    set(TOOLCHAIN_ROOT "/opt/spacemit" CACHE PATH "RISC-V 工具链根目录")
endif()
if(NOT DEFINED BOARD_TOOLCHAIN_PREFIX)
    set(BOARD_TOOLCHAIN_PREFIX "riscv64-unknown-linux-gnu" CACHE STRING "工具链前缀")
endif()

# 编译标志：RVV 1.0 + 半精度浮点向量 + 双精度浮点 ABI
# 允许通过 -DBOARD_MARCH=... 覆盖，方便同系列芯片微调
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

set(CMAKE_SYSROOT "${TOOLCHAIN_ROOT}/sysroot" CACHE PATH "" FORCE)
set(CMAKE_FIND_ROOT_PATH "${CMAKE_SYSROOT}" CACHE PATH "" FORCE)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER CACHE STRING "" FORCE)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY CACHE STRING "" FORCE)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY CACHE STRING "" FORCE)

set(CMAKE_C_FLAGS_INIT   "-march=${BOARD_MARCH} -mabi=${BOARD_MABI}" CACHE STRING "" FORCE)
set(CMAKE_CXX_FLAGS_INIT "-march=${BOARD_MARCH} -mabi=${BOARD_MABI}" CACHE STRING "" FORCE)

# ---------------------------------------------------------------------------
# 2. 计算后端开关
# ---------------------------------------------------------------------------
set(BOARD_ENABLE_SPACEMIT_IME ON CACHE BOOL "启用 SpacemiT IME 矩阵加速" FORCE)
set(BOARD_ENABLE_SPACEMIT_ORT ON CACHE BOOL "启用 SpacemiT ORT 推理后端" FORCE)
set(BOARD_ENABLE_RVV ON CACHE BOOL "启用 RISC-V Vector 扩展" FORCE)
set(BOARD_ENABLE_RV_ZFH ON CACHE BOOL "启用 RISC-V Zfh 扩展" FORCE)
set(BOARD_ENABLE_RV_ZICBOP ON CACHE BOOL "启用 RISC-V Zicbop 扩展" FORCE)
set(BOARD_ENABLE_RV_ZIHINTPAUSE ON CACHE BOOL "启用 RISC-V Zihintpause 扩展" FORCE)

# SpacemiT IME 私有扩展：xsmtvdotii，仅 ggml-cpu 的 spacemit 内核需要
set(BOARD_GGML_CPU_EXTRA_MARCH "_xsmtvdotii" CACHE STRING "ggml-cpu 额外 march 后缀" FORCE)

message(STATUS "[Board] ${BOARD_DISPLAY_NAME}")
message(STATUS "[Board] TOOLCHAIN_ROOT=${TOOLCHAIN_ROOT}")
message(STATUS "[Board] march=${BOARD_MARCH} mabi=${BOARD_MABI}")
message(STATUS "[Board] SpacemiT IME/ORT enabled")
