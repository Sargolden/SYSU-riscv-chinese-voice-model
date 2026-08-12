cmake_minimum_required(VERSION 3.10)

# 1. 定义项目名称
project(VoiceAssistant VERSION 3.0)

# 设置 C++ 标准
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED True)

# ==========================================================================
# 2. 架构识别 (x86 / RISC-V)
#    注意：RISC-V 的 -march 由 toolchain 文件负责设置，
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
    message(STATUS "[架构检测] -march 由 toolchain 文件控制，CMakeLists 不做额外设置")

    set(GGML_NATIVE OFF CACHE BOOL "禁用 GGML_NATIVE 以避免 x86 检测" FORCE)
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
    # llama.cpp / whisper.cpp 共享的 RVV 相关选项
    set(GGML_RVV ON CACHE BOOL "RISC-V 下启用向量扩展" FORCE)
    set(GGML_RV_ZFH ON CACHE BOOL "RISC-V 下启用 Zfh" FORCE)
    set(GGML_RV_ZICBOP ON CACHE BOOL "RISC-V 下启用 Zicbop" FORCE)
    set(GGML_RV_ZIHINTPAUSE ON CACHE BOOL "RISC-V 下启用 Zihintpause" FORCE)

    # SpacemiT IME 硬件矩阵单元（官方支持，加速 Q4_0/Q4_1 的 i8i4 GEMM）
    # 见 llama.cpp/docs/build-riscv64-spacemit.md
    set(GGML_CPU_RISCV64_SPACEMIT ON CACHE BOOL "RISC-V 下启用 SpacemiT IME" FORCE)
    set(RISCV64_SPACEMIT_IME_SPEC "RISCV64_SPACEMIT_IME1" CACHE STRING "SpacemiT IME 规格" FORCE)
endif()

if(TARGET_ARCH STREQUAL "riscv")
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
# 注意：保留 ggml 自己的 rv64gc_zfh_v_zvfh_zicbop_zihintpause 基准（含标量 zfh），
# 只在末尾补 xsmtvdotii。
if(TARGET_ARCH STREQUAL "riscv" AND TARGET ggml-cpu)
    target_compile_options(ggml-cpu PRIVATE -march=rv64gc_zfh_v_zvfh_zicbop_zihintpause_xsmtvdotii)
endif()

set(WHISPER_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(WHISPER_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
if(TARGET_ARCH STREQUAL "riscv")
    set(WHISPER_BLAS OFF CACHE BOOL "RISC-V 下关闭 BLAS" FORCE)
    set(WHISPER_CUBLAS OFF CACHE BOOL "RISC-V 下关闭 CUBLAS" FORCE)
    set(WHISPER_OPENBLAS OFF CACHE BOOL "RISC-V 下关闭 OpenBLAS" FORCE)
endif()
add_subdirectory(third_party/whisper.cpp)

set(SHERPA_ONNX_ENABLE_PYTHON OFF CACHE BOOL "" FORCE)
set(SHERPA_ONNX_ENABLE_TESTS OFF CACHE BOOL "" FORCE)
set(SHERPA_ONNX_ENABLE_C_API ON CACHE BOOL "" FORCE)

# ---- SpacemiT ORT 加速 (仅 RISC-V) ----
# 启用后 sherpa-onnx 使用 SpacemiT 官方 ORT (含 spacemit_ep，自动检测 X60 启用 RVV+IME)
# SpacemiT ORT 只提供 .so，因此必须 BUILD_SHARED_LIBS=ON
# llama.cpp / whisper.cpp 在此之前已 add_subdirectory，不受影响
if(TARGET_ARCH STREQUAL "riscv")
    set(SHERPA_ONNX_ENABLE_SPACEMIT ON CACHE BOOL "启用 SpacemiT ORT (RVV+IME 加速)" FORCE)
    set(BUILD_SHARED_LIBS ON CACHE BOOL "SpacemiT ORT 需要动态链接" FORCE)
    message(STATUS "[SpacemiT] 已启用 SpacemiT ORT 加速 (RVV+IME)")
endif()

add_subdirectory(third_party/sherpa-onnx)

# ==========================================================================
# 4. miniaudio (v2.1 音频后端)
# ==========================================================================
set(MINIAUDIO_INCLUDE_DIR "${CMAKE_SOURCE_DIR}/third_party/miniaudio" CACHE PATH "miniaudio 头文件路径" FORCE)

# ==========================================================================
# 5. WebRTC VAD (改用原版 C 源码编译)
# ==========================================================================
set(VAD_ROOT_DIR "${CMAKE_SOURCE_DIR}/third_party/vad")

# 收集原版 C 源码 (在 webrtc/common_audio/ 下递归查找)
file(GLOB_RECURSE VAD_SOURCES "${VAD_ROOT_DIR}/webrtc/common_audio/*.c")

set(VAD_STUB_SOURCES "${VAD_ROOT_DIR}/webrtc/common_audio/vad/vad_stubs.c")

if(VAD_SOURCES)
    add_library(webrtc-vad STATIC ${VAD_SOURCES} ${VAD_STUB_SOURCES})
    target_include_directories(webrtc-vad PUBLIC ${VAD_ROOT_DIR})
    set_target_properties(webrtc-vad PROPERTIES LINKER_LANGUAGE C)
    message(STATUS "[VAD] 成功找到 WebRTC VAD C 源文件，将编译为静态库")
else()
    message(WARNING "[VAD] 未在 ${VAD_ROOT_DIR}/webrtc/common_audio/ 下找到 .c 源文件，VAD 功能将被禁用！")
endif()

# ==========================================================================
# 6. 包含头文件目录
# ==========================================================================
include_directories(
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_SOURCE_DIR}/third_party/llama.cpp/include
    ${CMAKE_SOURCE_DIR}/third_party/whisper.cpp/include
    ${CMAKE_SOURCE_DIR}/third_party/whisper.cpp/ggml/include
    ${CMAKE_SOURCE_DIR}/third_party/sherpa-onnx
    ${MINIAUDIO_INCLUDE_DIR}
    ${VAD_ROOT_DIR}
)

# ==========================================================================
# 7. 生成可执行文件
# ==========================================================================
add_executable(voice_bot
    src/main.cpp
    src/AudioDevice_v2.1.cpp
    src/VAD.cpp
    src/SileroVAD.cpp
    src/ASR.cpp
    src/LLM.cpp
    src/TTS.cpp
    src/Timer.cpp
)

# ==========================================================================
# 8. 链接库
# ==========================================================================
target_link_libraries(voice_bot
    PRIVATE
        whisper
        llama
        sherpa-onnx-c-api
)

# RISC-V 动态库 RPATH（SpacemiT ORT 运行时依赖 libonnxruntime.so + libspacemit_ep.so）
# $ORIGIN/lib = 可执行文件同目录下的 lib/ 子目录
if(TARGET_ARCH STREQUAL "riscv")
    set_target_properties(voice_bot PROPERTIES
        BUILD_RPATH "$ORIGIN/lib"
        INSTALL_RPATH "$ORIGIN/lib"
    )
endif()

# 链接 WebRTC VAD 静态库（如果成功创建）
if(TARGET webrtc-vad)
    target_link_libraries(voice_bot PRIVATE webrtc-vad)
    target_compile_definitions(voice_bot PRIVATE HAS_WEBRTC_VAD)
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
message(STATUS " C++ 标准: C++${CMAKE_CXX_STANDARD}")
message(STATUS " 构建类型: ${CMAKE_BUILD_TYPE}")
message(STATUS " 音频后端: miniaudio (v2.1)")
if(TARGET_ARCH STREQUAL "riscv")
message(STATUS " SpacemiT ORT: ON (RVV+IME 加速)")
message(STATUS " 动态链接: ON (libonnxruntime.so + libspacemit_ep.so)")
endif()
message(STATUS "========================================")
message(STATUS "")
