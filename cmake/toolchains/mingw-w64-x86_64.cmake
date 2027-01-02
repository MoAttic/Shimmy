# SPDX-License-Identifier: MIT
# Cross build for 64-bit Windows with Clang and lld against the posix threads mingw-w64 runtime:
#   cmake -B build-mingw -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/mingw-w64-x86_64.cmake
# cmake/toolchains/mingw-w64-posix.cmake names the settings.
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(SHIMMY_MINGW_TRIPLE x86_64-w64-mingw32)
include("${CMAKE_CURRENT_LIST_DIR}/mingw-w64-posix.cmake")
