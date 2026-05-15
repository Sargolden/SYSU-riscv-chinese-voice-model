# Distributed under the OSI-approved BSD 3-Clause License.  See accompanying
# file Copyright.txt or https://cmake.org/licensing for details.

cmake_minimum_required(VERSION 3.5)

if("/home/sargolden/Downloads/kissfft-febd4caeed32e33ad8b2e0bb5ea77542c40f18ec.zip" STREQUAL "")
  message(FATAL_ERROR "LOCAL can't be empty")
endif()

if(NOT EXISTS "/home/sargolden/Downloads/kissfft-febd4caeed32e33ad8b2e0bb5ea77542c40f18ec.zip")
  message(FATAL_ERROR "File not found: /home/sargolden/Downloads/kissfft-febd4caeed32e33ad8b2e0bb5ea77542c40f18ec.zip")
endif()

if("SHA256" STREQUAL "")
  message(WARNING "File will not be verified since no URL_HASH specified")
  return()
endif()

if("497103e664168ebe39580b757adbe616f6cf85a16572af581ca7bc42d0ab13fd" STREQUAL "")
  message(FATAL_ERROR "EXPECT_VALUE can't be empty")
endif()

message(STATUS "verifying file...
     file='/home/sargolden/Downloads/kissfft-febd4caeed32e33ad8b2e0bb5ea77542c40f18ec.zip'")

file("SHA256" "/home/sargolden/Downloads/kissfft-febd4caeed32e33ad8b2e0bb5ea77542c40f18ec.zip" actual_value)

if(NOT "${actual_value}" STREQUAL "497103e664168ebe39580b757adbe616f6cf85a16572af581ca7bc42d0ab13fd")
  message(FATAL_ERROR "error: SHA256 hash of
  /home/sargolden/Downloads/kissfft-febd4caeed32e33ad8b2e0bb5ea77542c40f18ec.zip
does not match expected value
  expected: '497103e664168ebe39580b757adbe616f6cf85a16572af581ca7bc42d0ab13fd'
    actual: '${actual_value}'
")
endif()

message(STATUS "verifying file... done")
