# Install script for directory: /home/sargolden/SYSU-riscv-chinese-voice-model/third_party/sherpa-onnx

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
  file(INSTALL DESTINATION "${CMAKE_INSTALL_PREFIX}/lib" TYPE FILE FILES
    "/home/sargolden/SYSU-riscv-chinese-voice-model/build_riscv/_deps/onnxruntime-src/lib/libonnxruntime.so"
    "/home/sargolden/SYSU-riscv-chinese-voice-model/build_riscv/_deps/onnxruntime-src/lib/libonnxruntime.so.1"
    "/home/sargolden/SYSU-riscv-chinese-voice-model/build_riscv/_deps/onnxruntime-src/lib/libonnxruntime.so.1.20.2+spacemit"
    "/home/sargolden/SYSU-riscv-chinese-voice-model/build_riscv/_deps/onnxruntime-src/lib/libonnxruntime_providers_shared.so"
    )
endif()

if("x${CMAKE_INSTALL_COMPONENT}x" STREQUAL "xUnspecifiedx" OR NOT CMAKE_INSTALL_COMPONENT)
  file(INSTALL DESTINATION "${CMAKE_INSTALL_PREFIX}/lib" TYPE FILE FILES
    "/home/sargolden/SYSU-riscv-chinese-voice-model/build_riscv/_deps/onnxruntime-src/lib/libspacemit_ep.so"
    "/home/sargolden/SYSU-riscv-chinese-voice-model/build_riscv/_deps/onnxruntime-src/lib/libspacemit_ep.so.2"
    "/home/sargolden/SYSU-riscv-chinese-voice-model/build_riscv/_deps/onnxruntime-src/lib/libspacemit_ep.so.2.0.1"
    )
endif()

if("x${CMAKE_INSTALL_COMPONENT}x" STREQUAL "xUnspecifiedx" OR NOT CMAKE_INSTALL_COMPONENT)
  file(INSTALL DESTINATION "${CMAKE_INSTALL_PREFIX}/." TYPE FILE FILES "/home/sargolden/SYSU-riscv-chinese-voice-model/build_riscv/third_party/sherpa-onnx/sherpa-onnx.pc")
endif()

if(NOT CMAKE_INSTALL_LOCAL_ONLY)
  # Include the install script for each subdirectory.
  include("/home/sargolden/SYSU-riscv-chinese-voice-model/build_riscv/_deps/espeak_ng-build/cmake_install.cmake")
  include("/home/sargolden/SYSU-riscv-chinese-voice-model/build_riscv/third_party/sherpa-onnx/sherpa-onnx/cmake_install.cmake")

endif()

