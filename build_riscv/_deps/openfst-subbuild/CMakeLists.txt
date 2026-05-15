# Distributed under the OSI-approved BSD 3-Clause License.  See accompanying
# file Copyright.txt or https://cmake.org/licensing for details.

cmake_minimum_required(VERSION 3.22.1)

# We name the project and the target for the ExternalProject_Add() call
# to something that will highlight to the user what we are working on if
# something goes wrong and an error message is produced.

project(openfst-populate NONE)



include(ExternalProject)
ExternalProject_Add(openfst-populate
                     "UPDATE_DISCONNECTED" "False" "URL" "https://github.com/csukuangfj/openfst/archive/refs/tags/sherpa-onnx-2024-06-19.tar.gz" "https://hf-mirror.com/csukuangfj/sherpa-onnx-cmake-deps/resolve/main/openfst-sherpa-onnx-2024-06-19.tar.gz" "URL_HASH" "SHA256=5c98e82cc509c5618502dde4860b8ea04d843850ed57e6d6b590b644b268853d" "PATCH_COMMAND" "sed" "-i.bak" "s/enable_testing()//g" "src/CMakeLists.txt" "&&" "sed" "-i.bak" "s/add_subdirectory(test)//g" "src/CMakeLists.txt" "&&" "sed" "-i.bak" "/message/d" "src/script/CMakeLists.txt"
                    SOURCE_DIR          "/home/sargolden/SYSU-riscv-chinese-voice-model/build_riscv/_deps/openfst-src"
                    BINARY_DIR          "/home/sargolden/SYSU-riscv-chinese-voice-model/build_riscv/_deps/openfst-build"
                    CONFIGURE_COMMAND   ""
                    BUILD_COMMAND       ""
                    INSTALL_COMMAND     ""
                    TEST_COMMAND        ""
                    USES_TERMINAL_DOWNLOAD  YES
                    USES_TERMINAL_UPDATE    YES
)


