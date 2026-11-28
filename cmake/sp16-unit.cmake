# SPDX-License-Identifier: MIT
#
# CMake toolchain file for the TORAIZ SP-16 (SPEC 1.3): 32-bit ARM, ARMv7-A Cortex-A9 with NEON, EABI 5, the softfp
# calling convention, glibc 2.13, and the C++ runtime linked in statically.
#
# It expects an arm-linux-gnueabi cross toolchain on PATH and a glibc 2.13 sysroot, as in the sp16-toolchain:gcc11-egl
# Docker image (sysroot /opt/sp16/sysroot, qemu-arm installed). Set SP16_SYSROOT to use another sysroot.
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR arm)

set(SP16_SYSROOT "/opt/sp16/sysroot" CACHE PATH "glibc 2.13 sysroot of the SP-16")
set(CMAKE_C_COMPILER arm-linux-gnueabi-gcc)
set(CMAKE_CXX_COMPILER arm-linux-gnueabi-g++)
set(CMAKE_SYSROOT "${SP16_SYSROOT}")
set(CMAKE_FIND_ROOT_PATH "${SP16_SYSROOT}")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)

set(CMAKE_C_FLAGS_INIT "-march=armv7-a -mtune=cortex-a9 -mfpu=neon -mfloat-abi=softfp")
set(CMAKE_CXX_FLAGS_INIT "-march=armv7-a -mtune=cortex-a9 -mfpu=neon -mfloat-abi=softfp")
# The sysroot keeps its libraries in Debian's multiarch folders, which ld does not search for a library's own needs.
set(SP16_LINK "-static-libstdc++ -static-libgcc -Wl,--as-needed -Wl,-rpath-link=${SP16_SYSROOT}/lib/arm-linux-gnueabi:${SP16_SYSROOT}/usr/lib/arm-linux-gnueabi")
set(CMAKE_EXE_LINKER_FLAGS_INIT "${SP16_LINK}")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "${SP16_LINK}")
set(CMAKE_MODULE_LINKER_FLAGS_INIT "${SP16_LINK}")

# CTest runs the ARM programs (sixteen-check, the self-tests) under user-mode qemu with the sysroot's glibc.
set(CMAKE_CROSSCOMPILING_EMULATOR qemu-arm -L "${SP16_SYSROOT}")
