# Distributed under the OSI-approved BSD 3-Clause License.  See accompanying
# file Copyright.txt or https://cmake.org/licensing for details.

cmake_minimum_required(VERSION 3.22.1)

# We name the project and the target for the ExternalProject_Add() call
# to something that will highlight to the user what we are working on if
# something goes wrong and an error message is produced.

project(kaldi_native_fbank-populate NONE)



include(ExternalProject)
ExternalProject_Add(kaldi_native_fbank-populate
                     "UPDATE_DISCONNECTED" "False" "URL" "https://github.com/csukuangfj/kaldi-native-fbank/archive/refs/tags/v1.22.3.tar.gz" "https://hf-mirror.com/csukuangfj/sherpa-ncnn-cmake-deps/resolve/main/kaldi-native-fbank-1.22.3.tar.gz" "URL_HASH" "SHA256=9176cc66fc7ce1edf85cf355b06e320c57db6297df74277f575183468893cf61"
                    SOURCE_DIR          "/home/sargolden/SYSU-riscv-chinese-voice-model/build_riscv/_deps/kaldi_native_fbank-src"
                    BINARY_DIR          "/home/sargolden/SYSU-riscv-chinese-voice-model/build_riscv/_deps/kaldi_native_fbank-build"
                    CONFIGURE_COMMAND   ""
                    BUILD_COMMAND       ""
                    INSTALL_COMMAND     ""
                    TEST_COMMAND        ""
                    USES_TERMINAL_DOWNLOAD  YES
                    USES_TERMINAL_UPDATE    YES
)


