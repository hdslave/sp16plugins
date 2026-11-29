# SPDX-License-Identifier: MIT
cmake_minimum_required(VERSION 3.16)
project(sp16plugins_clap VERSION 0.2.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# The standard's headers (include/sixteen) and the CLAP 1.2.9 headers they build on (third_party/clap, MIT).
add_library(sp16plugins_headers INTERFACE)
target_include_directories(sp16plugins_headers INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include)
add_library(sp16plugins_clap_headers INTERFACE)
target_include_directories(sp16plugins_clap_headers SYSTEM INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/third_party/clap/include)

enable_testing()
add_subdirectory(conformance)
