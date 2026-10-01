cmake_minimum_required(VERSION 3.10)

# 1. 定义项目名称
project(VoiceAssistant VERSION 3.0)

# 设置 C++ 标准
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED True)

# Configure only sherpa and the diagnostics, without llama.cpp/SpeexDSP/ASR/TTS.
option(VAD_DIAGNOSTICS_ONLY "Build standalone VAD diagnostics only" OFF)
if(VAD_DIAGNOSTICS_ONLY)
    include(cmake/VadDiagnostics.cmake)
    return()
endif()

# ==========================================================================
# 2. 架构识别 (x86 / RISC-V)
#    注意：RISC-V 的 -march 由 board profile / toolchain 文件负责设置，
#    CMakeLists 不做任何 march 判断，避免与工具链冲突。
# ==========================================================================
if(NOT DEFINED ARCH_DETECTED)
    if(DEFINED CMAKE_SYSTEM_PROCESSOR)
        set(ARCH_DETECTED "${CMAKE_SYSTEM_PROCESSOR}")
    else()
        set(ARCH_DETECTED "${CMAKE_HOST_SYSTEM_PROCESSOR}")
    endif()
endif()

string(TOLOWER "${ARCH_DETECTED}" ARCH_LOWER)

if(ARCH_LOWER MATCHES "^(x86_64|amd64|i686|i386|x86)$")
    set(TARGET_ARCH "x86")
    message(STATUS "[架构检测] 检测到 x86 架构: ${ARCH_DETECTED}")
    include(CheckCXXCompilerFlag)
    check_cxx_compiler_flag("-mavx2" COMPILER_SUPPORTS_AVX2)
    check_cxx_compiler_flag("-msse4.2" COMPILER_SUPPORTS_SSE42)
    check_cxx_compiler_flag("-mfma" COMPILER_SUPPORTS_FMA)
    if(COMPILER_SUPPORTS_AVX2)
        add_compile_options(-mavx2)
    endif()
    if(COMPILER_SUPPORTS_SSE42)
        add_compile_options(-msse4.2)
    endif()
    if(COMPILER_SUPPORTS_FMA)
        add_compile_options(-mfma)
    endif()

elseif(ARCH_LOWER MATCHES "^(riscv64|riscv32|riscv)$")
    set(TARGET_ARCH "riscv")
    message(STATUS "[架构检测] 检测到 RISC-V 架构: ${ARCH_DETECTED}")

    # RISC-V 板级配置由 toolchain-riscv.cmake 加载；此处校验关键变量
    if(NOT DEFINED BOARD_NAME)
        message(FATAL_ERROR "[CMake] 检测到 RISC-V 目标但未设置 BOARD_NAME。"
                            "请使用 -DCMAKE_TOOLCHAIN_FILE=toolchain-riscv.cmake -DBOARD=<board> 配置")
    endif()
    message(STATUS "[架构检测] 板卡: ${BOARD_DISPLAY_NAME} (${BOARD_NAME})")
    message(STATUS "[架构检测] -march 由 board profile 控制，CMakeLists 不做额外设置")
else()
    set(TARGET_ARCH "unknown")
endif()

set(TARGET_ARCH "${TARGET_ARCH}" CACHE STRING "目标架构: x86 / riscv / unknown" FORCE)

# ==========================================================================
# 3. 引入第三方库
# ==========================================================================
set(LLAMA_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(LLAMA_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(LLAMA_BUILD_SERVER OFF CACHE BOOL "" FORCE)

# RISC-V 加速选项必须在 add_subdirectory(llama.cpp) 之前设置，
# 否则 llama.cpp 的 ggml 子构建读不到（GGML_RVV 等缓存变量在配置时点生效）
if(TARGET_ARCH STREQUAL "riscv")
    # 禁用原生检测，避免在交叉编译时探测主机 x86 特性
    set(GGML_NATIVE OFF CACHE BOOL "禁用 GGML_NATIVE 以避免 x86 检测" FORCE)

    # 板级 profile 控制是否启用 RVV/Zfh 等扩展
    if(BOARD_ENABLE_RVV)
        set(GGML_RVV ON CACHE BOOL "启用 RISC-V 向量扩展" FORCE)
    else()
        set(GGML_RVV OFF CACHE BOOL "禁用 RISC-V 向量扩展" FORCE)
    endif()
    if(BOARD_ENABLE_RV_ZFH)
        set(GGML_RV_ZFH ON CACHE BOOL "启用 RISC-V Zfh" FORCE)
    else()
        set(GGML_RV_ZFH OFF CACHE BOOL "禁用 RISC-V Zfh" FORCE)
    endif()
    if(BOARD_ENABLE_RV_ZICBOP)
        set(GGML_RV_ZICBOP ON CACHE BOOL "启用 RISC-V Zicbop" FORCE)
    else()
        set(GGML_RV_ZICBOP OFF CACHE BOOL "禁用 RISC-V Zicbop" FORCE)
    endif()
    if(BOARD_ENABLE_RV_ZIHINTPAUSE)
        set(GGML_RV_ZIHINTPAUSE ON CACHE BOOL "启用 RISC-V Zihintpause" FORCE)
    else()
        set(GGML_RV_ZIHINTPAUSE OFF CACHE BOOL "禁用 RISC-V Zihintpause" FORCE)
    endif()

    # SpacemiT IME 硬件矩阵单元（仅 SpacemiT 系列芯片支持）
    if(BOARD_ENABLE_SPACEMIT_IME)
        set(GGML_CPU_RISCV64_SPACEMIT ON CACHE BOOL "启用 SpacemiT IME" FORCE)
        set(RISCV64_SPACEMIT_IME_SPEC "RISCV64_SPACEMIT_IME1" CACHE STRING "SpacemiT IME 规格" FORCE)
    else()
        set(GGML_CPU_RISCV64_SPACEMIT OFF CACHE BOOL "禁用 SpacemiT IME" FORCE)
    endif()

    # 非 SpacemiT 板卡强制静态链接：sherpa-onnx 的预编译共享版 onnxruntime
    # 面向 T-Head 工具链 (RVV 0.7.1 + xtheadc)，无法在 SiFive 等无 RVV 核上运行；
    # 静态版为纯 rv64gc，且本地文件可覆盖下载（见 onnxruntime-linux-riscv64-static.cmake）
    if(NOT BOARD_ENABLE_SPACEMIT_ORT)
        set(BUILD_SHARED_LIBS OFF CACHE BOOL "非 SpacemiT 板卡使用静态 onnxruntime" FORCE)
    endif()

    # 关闭其他非 RISC-V 后端
    set(GGML_BLAS OFF CACHE BOOL "RISC-V 下关闭 BLAS" FORCE)
    set(GGML_CUDA OFF CACHE BOOL "RISC-V 下关闭 CUDA" FORCE)
    set(GGML_METAL OFF CACHE BOOL "RISC-V 下关闭 Metal" FORCE)
    set(GGML_VULKAN OFF CACHE BOOL "RISC-V 下关闭 Vulkan" FORCE)
    set(GGML_SYCL OFF CACHE BOOL "RISC-V 下关闭 SYCL" FORCE)
    set(GGML_RPC OFF CACHE BOOL "RISC-V 下关闭 RPC" FORCE)
    set(LLAMA_CURL OFF CACHE BOOL "RISC-V 下关闭 CURL" FORCE)
endif()
add_subdirectory(third_party/llama.cpp)

# SpacemiT IME 内核（ime1_kernels.cpp）使用 vmadot 指令（xsmtvdotii 扩展）。
# ggml-cpu 自身的 -march 不带该扩展，会覆盖 toolchain 的 march，因此这里追加。
# 只在启用 SpacemiT IME 且目标存在时追加，避免移植到无 IME 的板子时编译失败。
if(TARGET_ARCH STREQUAL "riscv" AND BOARD_ENABLE_SPACEMIT_IME AND TARGET ggml-cpu)
    # 基准 march 来自 board profile，此处只追加 SpacemiT 私有扩展
    target_compile_options(ggml-cpu PRIVATE -march=rv64gc_zfh_v_zvfh_zicbop_zihintpause_xsmtvdotii)
endif()

set(SHERPA_ONNX_ENABLE_PYTHON OFF CACHE BOOL "" FORCE)
set(SHERPA_ONNX_ENABLE_TESTS OFF CACHE BOOL "" FORCE)
set(SHERPA_ONNX_ENABLE_C_API ON CACHE BOOL "" FORCE)

# ---- SpacemiT ORT 加速 (仅该板卡启用时) ----
# SpacemiT ORT 只提供 .so，因此必须 BUILD_SHARED_LIBS=ON
# llama.cpp 在此之前已 add_subdirectory，不受影响
if(TARGET_ARCH STREQUAL "riscv" AND BOARD_ENABLE_SPACEMIT_ORT)
    set(SHERPA_ONNX_ENABLE_SPACEMIT ON CACHE BOOL "启用 SpacemiT ORT (RVV+IME 加速)" FORCE)
    set(BUILD_SHARED_LIBS ON CACHE BOOL "SpacemiT ORT 需要动态链接" FORCE)
    message(STATUS "[SpacemiT] 已启用 SpacemiT ORT 加速 (RVV+IME)")
else()
    set(SHERPA_ONNX_ENABLE_SPACEMIT OFF CACHE BOOL "禁用 SpacemiT ORT" FORCE)
endif()

add_subdirectory(third_party/sherpa-onnx)

# ==========================================================================
# 4. miniaudio (v2.1 音频后端)
# ==========================================================================
set(MINIAUDIO_INCLUDE_DIR "${CMAKE_SOURCE_DIR}/third_party/miniaudio" CACHE PATH "miniaudio 头文件路径" FORCE)

# ==========================================================================
# 5. SpeexDSP AEC (从精简子集编译，仅回声消除模块)
# ==========================================================================
set(SPEEXDSP_ROOT_DIR "${CMAKE_SOURCE_DIR}/third_party/speexdsp")

set(SPEEXDSP_AEC_SOURCES
    "${SPEEXDSP_ROOT_DIR}/libspeexdsp/mdf.c"
    "${SPEEXDSP_ROOT_DIR}/libspeexdsp/fftwrap.c"
    "${SPEEXDSP_ROOT_DIR}/libspeexdsp/smallft.c"
)

add_library(speexdsp-aec STATIC ${SPEEXDSP_AEC_SOURCES})
target_include_directories(speexdsp-aec PUBLIC
    "${SPEEXDSP_ROOT_DIR}/include"
    "${SPEEXDSP_ROOT_DIR}/libspeexdsp"
)
target_compile_definitions(speexdsp-aec PRIVATE USE_SMALLFT FLOATING_POINT EXPORT=)
set_target_properties(speexdsp-aec PROPERTIES LINKER_LANGUAGE C)
message(STATUS "[AEC] SpeexDSP 回声消除模块就绪")

# ==========================================================================
# 6. 包含头文件目录
# ==========================================================================
include_directories(
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_SOURCE_DIR}/third_party/llama.cpp/include
    ${CMAKE_SOURCE_DIR}/third_party/sherpa-onnx
    ${MINIAUDIO_INCLUDE_DIR}
)

# ==========================================================================
# 7. 生成可执行文件
# ==========================================================================
add_executable(voice_bot
    src/main.cpp
    src/AudioDevice.cpp
    src/SileroVAD.cpp
    src/ASR.cpp
    src/LLM.cpp
    src/TTS.cpp
    src/AecProcessor.cpp
    src/FarEndRefBuffer.cpp
)

# ==========================================================================
# 8. 链接库
# ==========================================================================
target_link_libraries(voice_bot
    PRIVATE
        llama
        sherpa-onnx-c-api
        speexdsp-aec
)

# RISC-V 动态库 RPATH（SpacemiT ORT 运行时依赖 libonnxruntime.so + libspacemit_ep.so）
# $ORIGIN/lib = 可执行文件同目录下的 lib/ 子目录
if(TARGET_ARCH STREQUAL "riscv" AND BOARD_ENABLE_SPACEMIT_ORT)
    set_target_properties(voice_bot PROPERTIES
        BUILD_RPATH "$ORIGIN/lib"
        INSTALL_RPATH "$ORIGIN/lib"
    )
endif()

if(UNIX)
    target_link_libraries(voice_bot PRIVATE pthread dl)
    find_package(ALSA QUIET)
    if(ALSA_FOUND)
        target_link_libraries(voice_bot PRIVATE ${ALSA_LIBRARIES})
        target_include_directories(voice_bot PRIVATE ${ALSA_INCLUDE_DIRS})
    endif()
    find_package(PulseAudio QUIET)
    if(PULSEAUDIO_FOUND)
        target_link_libraries(voice_bot PRIVATE ${PULSEAUDIO_LIBRARIES})
        target_include_directories(voice_bot PRIVATE ${PULSEAUDIO_INCLUDE_DIRS})
    endif()
endif()

# VAD 探针：vad_probe --config <ini> <16k-mono-pcm16.wav>
# 复用 voice_bot 的 SileroVAD 封装；同一 ini 下参数一致。
add_executable(vad_probe EXCLUDE_FROM_ALL tools/vad_probe.cpp src/SileroVAD.cpp)
target_link_libraries(vad_probe PRIVATE sherpa-onnx-c-api)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_executable(vad_capture EXCLUDE_FROM_ALL tools/vad_capture.cpp src/SileroVAD.cpp src/AudioDevice.cpp)
    target_link_libraries(vad_capture PRIVATE sherpa-onnx-c-api pthread dl)
endif()

# TTS RTF 基准（诊断工具，不参与默认构建）：tts_bench <model_dir> [threads] [provider] [rounds]
# 配置与 src/TTS.cpp 一致，答辩前对最终库复测 TTS RTF（替代已删除的 --test-tts）
add_executable(tts_bench EXCLUDE_FROM_ALL tools/tts_bench.cpp)
target_link_libraries(tts_bench PRIVATE sherpa-onnx-c-api)

# ==========================================================================
# 9. 编译定义 (根据架构)
# ==========================================================================
if(TARGET_ARCH STREQUAL "x86")
    target_compile_definitions(voice_bot PRIVATE TARGET_ARCH_X86 USE_SILERO_VAD)
elseif(TARGET_ARCH STREQUAL "riscv")
    target_compile_definitions(voice_bot PRIVATE TARGET_ARCH_RISCV USE_SILERO_VAD)
endif()

# ==========================================================================
# 10. 构建信息汇总
# ==========================================================================
message(STATUS "")
message(STATUS "========================================")
message(STATUS " VoiceAssistant v${PROJECT_VERSION} 构建配置")
message(STATUS "========================================")
message(STATUS " 目标架构: ${TARGET_ARCH} (${ARCH_DETECTED})")
if(TARGET_ARCH STREQUAL "riscv")
message(STATUS " 目标板卡: ${BOARD_DISPLAY_NAME} (${BOARD_NAME})")
message(STATUS " RVV:      ${BOARD_ENABLE_RVV}")
message(STATUS " Zfh:      ${BOARD_ENABLE_RV_ZFH}")
message(STATUS " SpacemiT IME: ${BOARD_ENABLE_SPACEMIT_IME}")
message(STATUS " SpacemiT ORT: ${BOARD_ENABLE_SPACEMIT_ORT}")
endif()
message(STATUS " C++ 标准: C++${CMAKE_CXX_STANDARD}")
message(STATUS " 构建类型: ${CMAKE_BUILD_TYPE}")
message(STATUS " 音频后端: miniaudio (v2.1)")
message(STATUS "========================================")
message(STATUS "")
