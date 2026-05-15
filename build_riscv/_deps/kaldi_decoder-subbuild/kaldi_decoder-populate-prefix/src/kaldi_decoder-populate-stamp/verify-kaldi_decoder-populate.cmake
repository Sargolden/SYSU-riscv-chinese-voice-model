# Distributed under the OSI-approved BSD 3-Clause License.  See accompanying
# file Copyright.txt or https://cmake.org/licensing for details.

cmake_minimum_required(VERSION 3.5)

if("/home/sargolden/Downloads/kaldi-decoder-0.2.10.tar.gz" STREQUAL "")
  message(FATAL_ERROR "LOCAL can't be empty")
endif()

if(NOT EXISTS "/home/sargolden/Downloads/kaldi-decoder-0.2.10.tar.gz")
  message(FATAL_ERROR "File not found: /home/sargolden/Downloads/kaldi-decoder-0.2.10.tar.gz")
endif()

if("SHA256" STREQUAL "")
  message(WARNING "File will not be verified since no URL_HASH specified")
  return()
endif()

if("a3d602edc1f422acfe663153faf3f0a716305ec1f95b8fcf9d28d301d6827309" STREQUAL "")
  message(FATAL_ERROR "EXPECT_VALUE can't be empty")
endif()

message(STATUS "verifying file...
     file='/home/sargolden/Downloads/kaldi-decoder-0.2.10.tar.gz'")

file("SHA256" "/home/sargolden/Downloads/kaldi-decoder-0.2.10.tar.gz" actual_value)

if(NOT "${actual_value}" STREQUAL "a3d602edc1f422acfe663153faf3f0a716305ec1f95b8fcf9d28d301d6827309")
  message(FATAL_ERROR "error: SHA256 hash of
  /home/sargolden/Downloads/kaldi-decoder-0.2.10.tar.gz
does not match expected value
  expected: 'a3d602edc1f422acfe663153faf3f0a716305ec1f95b8fcf9d28d301d6827309'
    actual: '${actual_value}'
")
endif()

message(STATUS "verifying file... done")
