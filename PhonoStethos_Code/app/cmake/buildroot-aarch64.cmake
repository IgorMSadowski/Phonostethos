# ARM64 cross-compilation settings for the PhonoStethos server.
# CMake uses the Buildroot compilers, headers and libraries to build for the Pi.
# The main Makefile passes this file through CMAKE_TOOLCHAIN_FILE.
# CMake toolchains: https://cmake.org/cmake/help/latest/manual/cmake-toolchains.7.html

# Default Buildroot location. CACHE PATH stores this setting in the CMake cache.
set(BUILDROOT_DIR "/home/igor/buildroot/buildroot-2026.08" CACHE PATH
    "Buildroot source and output directory")
# Location of Buildroot tools executed on the laptop.
set(BUILDROOT_HOST "${BUILDROOT_DIR}/output/host")
# Operating system of the target device.
set(CMAKE_SYSTEM_NAME Linux)
# Target architecture: 64-bit ARM.
set(CMAKE_SYSTEM_PROCESSOR aarch64)
# Cross-compiler for C source files.
set(CMAKE_C_COMPILER "${BUILDROOT_HOST}/bin/aarch64-linux-gcc")
# Cross-compiler for C++ source files.
set(CMAKE_CXX_COMPILER "${BUILDROOT_HOST}/bin/aarch64-linux-g++")
# Directory containing the ARM64 headers and libraries supplied by Buildroot.
set(CMAKE_SYSROOT
    "${BUILDROOT_HOST}/aarch64-buildroot-linux-gnu/sysroot")
# Use the target sysroot when looking for compilation dependencies.
set(CMAKE_FIND_ROOT_PATH "${CMAKE_SYSROOT}")
# Find executable build tools on the laptop.
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
# Find libraries in the ARM64 sysroot.
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
# Find headers in the ARM64 sysroot.
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
# Find CMake packages in the ARM64 sysroot.
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)

# Prefix library/include paths reported by pkg-config with the target sysroot.
set(ENV{PKG_CONFIG_SYSROOT_DIR} "${CMAKE_SYSROOT}")
# Set the pkg-config search directories to Buildroot's target .pc files.
set(ENV{PKG_CONFIG_LIBDIR}
    "${CMAKE_SYSROOT}/usr/lib/pkgconfig:${CMAKE_SYSROOT}/usr/share/pkgconfig")
