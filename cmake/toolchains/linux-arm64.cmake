# SPDX-License-Identifier: MIT
# Cross build for 64-bit ARM Linux with Clang and lld, from a Linux machine of another processor:
#   cmake -B build-arm64 -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/linux-arm64.cmake
#
#   SHIMMY_ARM64_SYSROOT   folder with the unpacked Debian arm64 packages, empty for those installed beside the
#                          packages of the build machine
#   SHIMMY_ARM64_CPU       the slowest processor the build runs on, cortex-a53 by default, whose code every later
#                          64-bit ARM runs
#   SHIMMY_LLVM_MAJOR and SHIMMY_LLVM_BIN_DIR   see cmake/ShimmyLlvm.cmake
include("${CMAKE_CURRENT_LIST_DIR}/../ShimmyLlvm.cmake")
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)
set(shimmy_arm64_triple aarch64-linux-gnu)
set(SHIMMY_ARM64_SYSROOT "" CACHE PATH "Folder with the unpacked arm64 packages, empty for those of the machine")
set(SHIMMY_ARM64_CPU cortex-a53 CACHE STRING "Slowest processor of the arm64 build")
if(SHIMMY_ARM64_SYSROOT AND NOT IS_DIRECTORY "${SHIMMY_ARM64_SYSROOT}/usr")
    message(FATAL_ERROR "SHIMMY_ARM64_SYSROOT ${SHIMMY_ARM64_SYSROOT} holds no usr folder. "
        "Fix: unpack the arm64 packages there.")
endif()
# The C library names its loader under /lib, which an installed Debian links to usr/lib and dpkg -x does not.
if(SHIMMY_ARM64_SYSROOT AND NOT IS_DIRECTORY "${SHIMMY_ARM64_SYSROOT}/lib")
    message(FATAL_ERROR "SHIMMY_ARM64_SYSROOT ${SHIMMY_ARM64_SYSROOT} holds no lib folder. "
        "Fix: link its lib to usr/lib.")
endif()
shimmy_find_llvm_tool(CMAKE_C_COMPILER clang REQUIRED)
shimmy_find_llvm_tool(CMAKE_CXX_COMPILER clang++ REQUIRED)
shimmy_find_llvm_tool(shimmy_arm64_ar llvm-ar REQUIRED)
shimmy_find_llvm_tool(shimmy_arm64_ranlib llvm-ranlib REQUIRED)
shimmy_find_llvm_tool(shimmy_arm64_lld ld.lld REQUIRED)
set(CMAKE_AR "${shimmy_arm64_ar}" CACHE FILEPATH "Archiver")
set(CMAKE_RANLIB "${shimmy_arm64_ranlib}" CACHE FILEPATH "Ranlib")
set(CMAKE_C_COMPILER_TARGET ${shimmy_arm64_triple})
set(CMAKE_CXX_COMPILER_TARGET ${shimmy_arm64_triple})
set(CMAKE_LIBRARY_ARCHITECTURE ${shimmy_arm64_triple})
set(CMAKE_SYSROOT "${SHIMMY_ARM64_SYSROOT}")
set(CMAKE_C_FLAGS_INIT "-mcpu=${SHIMMY_ARM64_CPU}")
set(CMAKE_CXX_FLAGS_INIT "-mcpu=${SHIMMY_ARM64_CPU}")
foreach(shimmy_arm64_kind EXE SHARED MODULE)
    set(CMAKE_${shimmy_arm64_kind}_LINKER_FLAGS_INIT "-fuse-ld=lld")
endforeach()

# Programs come from the build machine. Headers and libraries come from the sysroot when there is one.
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
if(SHIMMY_ARM64_SYSROOT)
    set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
    set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
    set(ENV{PKG_CONFIG_SYSROOT_DIR} "${SHIMMY_ARM64_SYSROOT}")
endif()
# The pkg-config of the build machine answers for the arm64 packages alone.
set(ENV{PKG_CONFIG_LIBDIR}
    "${SHIMMY_ARM64_SYSROOT}/usr/lib/${shimmy_arm64_triple}/pkgconfig:${SHIMMY_ARM64_SYSROOT}/usr/share/pkgconfig")
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES SHIMMY_LLVM_MAJOR SHIMMY_LLVM_BIN_DIR SHIMMY_ARM64_SYSROOT
    SHIMMY_ARM64_CPU)
