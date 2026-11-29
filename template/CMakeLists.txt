# SPDX-License-Identifier: MIT
#
# A starter project for sp16plugins plug-ins: one .clap file with two plug-ins, a polyphonic instrument and a stereo
# effect. Copy this folder to begin your own (docs/getting-started.md).
#
#   Desktop:  cmake -S . -B build && cmake --build build
#   The unit: cmake -S . -B build-unit -DCMAKE_TOOLCHAIN_FILE=cmake/sp16plugins-unit.cmake && cmake --build build-unit
cmake_minimum_required(VERSION 3.16)
project(template_plugins VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

include(cmake/sp16plugins.cmake)

# The one .clap file. Projects may store its name (SPEC 1, Format and binary): keep it in every release.
sp16plugins_add_plugin(template-plugins
  src/entry.cpp
  src/plugin_base.cpp
  src/canvas.cpp
  src/synth.cpp
  src/synth_screen.cpp
  src/presets.cpp
  src/filter.cpp)

if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
  target_compile_options(template-plugins PRIVATE -Wall -Wextra -Wno-unused-parameter)
endif()

# ctest runs the conformance kit's checker on the plug-in when you tell CMake where it is:
#   cmake -S . -B build -DSP16PLUGINS_CHECK=/path/to/sp16plugins-check
set(SP16PLUGINS_CHECK "" CACHE FILEPATH "The conformance kit's sp16plugins-check, to run it with ctest")
if(SP16PLUGINS_CHECK)
  enable_testing()
  if(APPLE)
    set(_clap "$<TARGET_BUNDLE_DIR:template-plugins>")
  else()
    set(_clap "$<TARGET_FILE:template-plugins>")
  endif()
  add_test(NAME sp16plugins-check COMMAND ${SP16PLUGINS_CHECK} -j 3 ${_clap})
endif()
