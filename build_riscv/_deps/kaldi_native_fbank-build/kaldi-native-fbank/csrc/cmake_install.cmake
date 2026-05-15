# Install script for directory: /home/sargolden/SYSU-riscv-chinese-voice-model/build_riscv/_deps/kaldi_native_fbank-src/kaldi-native-fbank/csrc

# Set the install prefix
if(NOT DEFINED CMAKE_INSTALL_PREFIX)
  set(CMAKE_INSTALL_PREFIX "/usr/local")
endif()
string(REGEX REPLACE "/$" "" CMAKE_INSTALL_PREFIX "${CMAKE_INSTALL_PREFIX}")

# Set the install configuration name.
if(NOT DEFINED CMAKE_INSTALL_CONFIG_NAME)
  if(BUILD_TYPE)
    string(REGEX REPLACE "^[^A-Za-z0-9_]+" ""
           CMAKE_INSTALL_CONFIG_NAME "${BUILD_TYPE}")
  else()
    set(CMAKE_INSTALL_CONFIG_NAME "Release")
  endif()
  message(STATUS "Install configuration: \"${CMAKE_INSTALL_CONFIG_NAME}\"")
endif()

# Set the component getting installed.
if(NOT CMAKE_INSTALL_COMPONENT)
  if(COMPONENT)
    message(STATUS "Install component: \"${COMPONENT}\"")
    set(CMAKE_INSTALL_COMPONENT "${COMPONENT}")
  else()
    set(CMAKE_INSTALL_COMPONENT)
  endif()
endif()

# Install shared libraries without execute permission?
if(NOT DEFINED CMAKE_INSTALL_SO_NO_EXE)
  set(CMAKE_INSTALL_SO_NO_EXE "1")
endif()

# Is this installation the result of a crosscompile?
if(NOT DEFINED CMAKE_CROSSCOMPILING)
  set(CMAKE_CROSSCOMPILING "TRUE")
endif()

# Set default install directory permissions.
if(NOT DEFINED CMAKE_OBJDUMP)
  set(CMAKE_OBJDUMP "/opt/spacemit/bin/riscv64-unknown-linux-gnu-objdump")
endif()

if("x${CMAKE_INSTALL_COMPONENT}x" STREQUAL "xUnspecifiedx" OR NOT CMAKE_INSTALL_COMPONENT)
  file(INSTALL DESTINATION "${CMAKE_INSTALL_PREFIX}/lib" TYPE STATIC_LIBRARY FILES "/home/sargolden/SYSU-riscv-chinese-voice-model/build_riscv/lib/libkaldi-native-fbank-core.a")
endif()

if("x${CMAKE_INSTALL_COMPONENT}x" STREQUAL "xUnspecifiedx" OR NOT CMAKE_INSTALL_COMPONENT)
  file(INSTALL DESTINATION "${CMAKE_INSTALL_PREFIX}/include/kaldi-native-fbank/csrc" TYPE FILE FILES
    "/home/sargolden/SYSU-riscv-chinese-voice-model/build_riscv/_deps/kaldi_native_fbank-src/kaldi-native-fbank/csrc/feature-fbank.h"
    "/home/sargolden/SYSU-riscv-chinese-voice-model/build_riscv/_deps/kaldi_native_fbank-src/kaldi-native-fbank/csrc/feature-functions.h"
    "/home/sargolden/SYSU-riscv-chinese-voice-model/build_riscv/_deps/kaldi_native_fbank-src/kaldi-native-fbank/csrc/feature-mfcc.h"
    "/home/sargolden/SYSU-riscv-chinese-voice-model/build_riscv/_deps/kaldi_native_fbank-src/kaldi-native-fbank/csrc/feature-raw-audio-samples.h"
    "/home/sargolden/SYSU-riscv-chinese-voice-model/build_riscv/_deps/kaldi_native_fbank-src/kaldi-native-fbank/csrc/feature-window.h"
    "/home/sargolden/SYSU-riscv-chinese-voice-model/build_riscv/_deps/kaldi_native_fbank-src/kaldi-native-fbank/csrc/istft.h"
    "/home/sargolden/SYSU-riscv-chinese-voice-model/build_riscv/_deps/kaldi_native_fbank-src/kaldi-native-fbank/csrc/kaldi-math.h"
    "/home/sargolden/SYSU-riscv-chinese-voice-model/build_riscv/_deps/kaldi_native_fbank-src/kaldi-native-fbank/csrc/log.h"
    "/home/sargolden/SYSU-riscv-chinese-voice-model/build_riscv/_deps/kaldi_native_fbank-src/kaldi-native-fbank/csrc/mel-computations.h"
    "/home/sargolden/SYSU-riscv-chinese-voice-model/build_riscv/_deps/kaldi_native_fbank-src/kaldi-native-fbank/csrc/online-feature.h"
    "/home/sargolden/SYSU-riscv-chinese-voice-model/build_riscv/_deps/kaldi_native_fbank-src/kaldi-native-fbank/csrc/rfft.h"
    "/home/sargolden/SYSU-riscv-chinese-voice-model/build_riscv/_deps/kaldi_native_fbank-src/kaldi-native-fbank/csrc/stft.h"
    "/home/sargolden/SYSU-riscv-chinese-voice-model/build_riscv/_deps/kaldi_native_fbank-src/kaldi-native-fbank/csrc/whisper-feature.h"
    )
endif()

