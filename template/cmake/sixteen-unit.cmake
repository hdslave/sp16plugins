# SPDX-License-Identifier: MIT
#
# CMake toolchain file for the unit, the TORAIZ SP-16 (SPEC 1, Format and binary): 32-bit ARMv7-A, Cortex-A9 with
# NEON, the soft-float calling convention (softfp), glibc 2.13, the C++ runtime linked in statically.
#
#   cmake -S . -B build-unit -DCMAKE_TOOLCHAIN_FILE=cmake/sixteen-unit.cmake
#
# It expects a GCC cross toolchain with the prefix arm-linux-gnueabi- in /opt/sp16/toolchain and a glibc 2.13
# sysroot in /opt/sp16/sysroot (toolchain/Dockerfile builds both). Other places:
#   -DSIXTEEN_TOOLCHAIN_DIR=<dir with bin/arm-linux-gnueabi-gcc> -DSIXTEEN_SYSROOT=<dir>
# or the environment variables of the same names.

set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR arm)

if(NOT SIXTEEN_TOOLCHAIN_DIR)
  if(DEFINED ENV{SIXTEEN_TOOLCHAIN_DIR})
    set(SIXTEEN_TOOLCHAIN_DIR "$ENV{SIXTEEN_TOOLCHAIN_DIR}")
  else()
    set(SIXTEEN_TOOLCHAIN_DIR /opt/sp16/toolchain)
  endif()
endif()
if(NOT SIXTEEN_SYSROOT)
  if(DEFINED ENV{SIXTEEN_SYSROOT})
    set(SIXTEEN_SYSROOT "$ENV{SIXTEEN_SYSROOT}")
  else()
    set(SIXTEEN_SYSROOT /opt/sp16/sysroot)
  endif()
endif()
# CMake reads this file again for its compiler checks; these two must reach them.
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES SIXTEEN_TOOLCHAIN_DIR SIXTEEN_SYSROOT)

set(CMAKE_C_COMPILER "${SIXTEEN_TOOLCHAIN_DIR}/bin/arm-linux-gnueabi-gcc")
set(CMAKE_CXX_COMPILER "${SIXTEEN_TOOLCHAIN_DIR}/bin/arm-linux-gnueabi-g++")
set(CMAKE_SYSROOT "${SIXTEEN_SYSROOT}")

# The CPU and the float ABI. softfp passes floats in integer registers (the unit's ABI) but still uses the VFP and
# NEON units for the arithmetic; -mfloat-abi=hard would not load on the unit.
set(_cpu "-march=armv7-a -mtune=cortex-a9 -mfpu=neon -mfloat-abi=softfp")
set(CMAKE_C_FLAGS_INIT "${_cpu}")
set(CMAKE_CXX_FLAGS_INIT "${_cpu}")

# The unit has no C++ runtime of the right version: link libstdc++ and libgcc into the .clap (SPEC 1).
set(CMAKE_SHARED_LINKER_FLAGS_INIT "-static-libstdc++ -static-libgcc")
set(CMAKE_MODULE_LINKER_FLAGS_INIT "-static-libstdc++ -static-libgcc")

set(CMAKE_FIND_ROOT_PATH "${SIXTEEN_SYSROOT}")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)

set(SIXTEEN_UNIT ON)
