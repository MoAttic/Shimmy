# SPDX-License-Identifier: MIT
# Cross build for 32-bit Windows with Clang and lld against the posix threads mingw-w64 runtime:
#   cmake -B build-mingw32 -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/mingw-w64-i686.cmake
# cmake/toolchains/mingw-w64-posix.cmake names the settings.
set(CMAKE_SYSTEM_PROCESSOR i686)
set(SHIMMY_MINGW_TRIPLE i686-w64-mingw32)
include("${CMAKE_CURRENT_LIST_DIR}/mingw-w64-posix.cmake")
