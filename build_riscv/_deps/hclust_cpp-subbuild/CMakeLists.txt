# Distributed under the OSI-approved BSD 3-Clause License.  See accompanying
# file Copyright.txt or https://cmake.org/licensing for details.

cmake_minimum_required(VERSION 3.22.1)

# We name the project and the target for the ExternalProject_Add() call
# to something that will highlight to the user what we are working on if
# something goes wrong and an error message is produced.

project(hclust_cpp-populate NONE)



include(ExternalProject)
ExternalProject_Add(hclust_cpp-populate
                     "UPDATE_DISCONNECTED" "False" "URL" "https://github.com/csukuangfj/hclust-cpp/archive/refs/tags/2024-09-29.tar.gz" "https://hf-mirror.com/csukuangfj/sherpa-onnx-cmake-deps/resolve/main/hclust-cpp-2024-09-29.tar.gz" "URL_HASH" "SHA256=abab51448a3cb54272aae07522970306e0b2cc6479d59d7b19e7aee4d6cedd33"
                    SOURCE_DIR          "/home/sargolden/SYSU-riscv-chinese-voice-model/build_riscv/_deps/hclust_cpp-src"
                    BINARY_DIR          "/home/sargolden/SYSU-riscv-chinese-voice-model/build_riscv/_deps/hclust_cpp-build"
                    CONFIGURE_COMMAND   ""
                    BUILD_COMMAND       ""
                    INSTALL_COMMAND     ""
                    TEST_COMMAND        ""
                    USES_TERMINAL_DOWNLOAD  YES
                    USES_TERMINAL_UPDATE    YES
)


