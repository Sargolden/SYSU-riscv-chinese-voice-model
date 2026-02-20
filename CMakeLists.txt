cmake_minimum_required(VERSION 3.10)

# 1. 定义项目名称
project(VoiceAssistant VERSION 1.0)

# 设置 C++ 标准
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED True)

# 引入第三方库
# 编译 Llama.cpp 
set(LLAMA_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(LLAMA_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(LLAMA_BUILD_SERVER OFF CACHE BOOL "" FORCE)
add_subdirectory(third_party/llama.cpp)

# 编译 Whisper.cpp 
set(WHISPER_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(WHISPER_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
add_subdirectory(third_party/whisper.cpp)

# 编译 Sherpa-onnx 
set(SHERPA_ONNX_ENABLE_PYTHON OFF CACHE BOOL "" FORCE)
set(SHERPA_ONNX_ENABLE_TESTS OFF CACHE BOOL "" FORCE)
set(SHERPA_ONNX_ENABLE_C_API ON CACHE BOOL "" FORCE)
add_subdirectory(third_party/sherpa-onnx)

# 查找系统库 (SDL2)
find_package(SDL2 REQUIRED)

# 包含头文件目录
include_directories(
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/third_party/llama.cpp/include
    ${CMAKE_SOURCE_DIR}/third_party/whisper.cpp/include
    ${CMAKE_SOURCE_DIR}/third_party/whisper.cpp/ggml/include
    ${CMAKE_SOURCE_DIR}/third_party/sherpa-onnx
    )

# --- 【关键步骤 1】先生成可执行文件！ ---
# 把所有的 .cpp 源文件都加进去
add_executable(voice_bot 
    src/main_test.cpp        
    src/AudioDevice.cpp
    src/ASR.cpp
    src/LLM.cpp
    src/TTS.cpp
)

# --- 【关键步骤 2】然后再链接库 ---
# 只有上面那句执行了，这里才能找到 voice_bot
target_link_libraries(voice_bot 
    PRIVATE 
    SDL2::SDL2
    whisper
    llama
    sherpa-onnx-c-api
)

# Linux 只有时需要的额外链接
if(UNIX)
    target_link_libraries(voice_bot PRIVATE pthread dl)
endif()