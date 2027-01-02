# SPDX-License-Identifier: MIT
# What the files of cmake/toolchains set, with stand-ins for the LLVM programs, the NDK and the mingw gcc.
# The ctest runs test_shimmy_toolchain_* build real programs with them where a machine holds the packages.
#   cmake -P tests/cmake/toolchains_test.cmake
cmake_minimum_required(VERSION 3.25)
get_filename_component(root "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(fixtures "${CMAKE_CURRENT_LIST_DIR}/fixtures")
include("${root}/cmake/ShimmyLlvm.cmake")
include("${root}/cmake/ShimmyAndroidApk.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/recorder.cmake")

# The search itself, on a machine without the program and then with it.
function(find_program out)
    cmake_parse_arguments(F "" "" "NAMES" ${ARGN})
    set_property(GLOBAL PROPERTY SEARCHED "${F_NAMES}")
    get_property(program GLOBAL PROPERTY PROGRAM)
    set(${out} "${program}" PARENT_SCOPE)
endfunction()
forget()
shimmy_find_llvm_tool(tool clang)
expect_nothing_refused("a missing program is no error by itself")
shimmy_find_llvm_tool(tool clang REQUIRED)
expect_in(REFUSED "No clang of LLVM 23 was found" "a missing program that a toolchain needs is refused")
set_property(GLOBAL PROPERTY PROGRAM /llvm/clang-22)
shimmy_find_llvm_tool(tool clang MAJOR 22 REQUIRED)
set_property(GLOBAL PROPERTY GOT "${tool}|")
expect_in(GOT "/llvm/clang-22|" "the program is answered")
expect_in(SEARCHED "clang-22;clang" "the name with the release comes first")

function(shimmy_find_llvm_tool out tool)
    set(${out} "/llvm/${tool}" PARENT_SCOPE)
endfunction()

# Reads one toolchain file as a build does and keeps what it set.
function(load toolchain)
    forget()
    set_property(GLOBAL PROPERTY NEXT_OUTPUT "${root}")
    include("${root}/cmake/toolchains/${toolchain}.cmake")
    set(got "")
    foreach(name CMAKE_SYSTEM_NAME CMAKE_SYSTEM_PROCESSOR CMAKE_SYSROOT CMAKE_RC_COMPILER CMAKE_C_COMPILER
                 CMAKE_CXX_COMPILER CMAKE_C_COMPILER_TARGET CMAKE_AR CMAKE_RANLIB CMAKE_STRIP CMAKE_C_FLAGS_INIT
                 CMAKE_CXX_FLAGS_INIT CMAKE_C_FLAGS CMAKE_CXX_FLAGS CMAKE_EXE_LINKER_FLAGS_INIT
                 CMAKE_SHARED_LINKER_FLAGS_INIT CMAKE_EXE_LINKER_FLAGS CMAKE_SHARED_LINKER_FLAGS
                 CMAKE_MODULE_LINKER_FLAGS CMAKE_FIND_ROOT_PATH_MODE_LIBRARY CMAKE_TRY_COMPILE_PLATFORM_VARIABLES
                 ANDROID_ABI ANDROID_PLATFORM ANDROID_ARM_MODE)
        string(APPEND got "${name}=${${name}}|\n")
    endforeach()
    string(APPEND got "PKG_CONFIG_LIBDIR=$ENV{PKG_CONFIG_LIBDIR}|\nPKG_CONFIG_SYSROOT_DIR=$ENV{PKG_CONFIG_SYSROOT_DIR}|\n")
    set_property(GLOBAL PROPERTY GOT "${got}")
    foreach(name CMAKE_AR CMAKE_RANLIB CMAKE_STRIP)
        unset(${name} CACHE)
    endforeach()
endfunction()

# Windows: the newest posix gcc, by number and not by letter, for both processors.
foreach(pair "x86_64;x86_64-w64-mingw32" "i686;i686-w64-mingw32")
    list(GET pair 0 cpu)
    list(GET pair 1 triple)
    set_property(GLOBAL PROPERTY LISTED "${fixtures}/mingw/14-posix;${fixtures}/mingw/9-posix")
    load(mingw-w64-${cpu})
    expect_nothing_refused("the ${cpu} Windows toolchain loads")
    foreach(line "CMAKE_SYSTEM_NAME=Windows|" "CMAKE_SYSTEM_PROCESSOR=${cpu}|" "CMAKE_C_COMPILER=/llvm/clang|"
                 "CMAKE_CXX_COMPILER=/llvm/clang++|" "CMAKE_C_COMPILER_TARGET=${triple}|" "CMAKE_AR=/llvm/llvm-ar|"
                 "CMAKE_RC_COMPILER=${triple}-windres|" "CMAKE_FIND_ROOT_PATH_MODE_LIBRARY=ONLY|"
                 "-pthread -static-libgcc -B${fixtures}/mingw/14-posix -L${fixtures}/mingw/14-posix"
                 "-stdlib++-isystem ${fixtures}/mingw/14-posix/include/c++/${triple} "
                 "CMAKE_EXE_LINKER_FLAGS_INIT=-fuse-ld=lld -static -static-libgcc|"
                 "CMAKE_SHARED_LINKER_FLAGS_INIT=-fuse-ld=lld -static -static-libgcc|")
        expect_in(GOT "${line}" "the ${cpu} Windows toolchain")
    endforeach()
endforeach()

set(SHIMMY_MINGW_GCC_DIR "${fixtures}/none")
load(mingw-w64-x86_64)
expect_in(REFUSED "holds no C++ headers" "a mingw gcc without its C++ package is refused")
load(mingw-w64-posix)
expect_in(REFUSED "is a part of" "the shared part alone is refused")

# arm64 Linux with a sysroot, then with the packages of the machine and another processor.
set(SHIMMY_ARM64_SYSROOT "${fixtures}/arm64")
load(linux-arm64)
expect_nothing_refused("the arm64 toolchain loads")
foreach(line "CMAKE_SYSTEM_NAME=Linux|" "CMAKE_SYSTEM_PROCESSOR=aarch64|" "CMAKE_C_COMPILER_TARGET=aarch64-linux-gnu|"
             "CMAKE_SYSROOT=${fixtures}/arm64|" "CMAKE_C_FLAGS_INIT=-mcpu=cortex-a53|"
             "CMAKE_EXE_LINKER_FLAGS_INIT=-fuse-ld=lld|" "CMAKE_FIND_ROOT_PATH_MODE_LIBRARY=ONLY|"
             "PKG_CONFIG_LIBDIR=${fixtures}/arm64/usr/lib/aarch64-linux-gnu/pkgconfig:${fixtures}/arm64/usr/share/pkgconfig|"
             "PKG_CONFIG_SYSROOT_DIR=${fixtures}/arm64|")
    expect_in(GOT "${line}" "the arm64 toolchain")
endforeach()
unset(ENV{PKG_CONFIG_SYSROOT_DIR})
set(SHIMMY_ARM64_SYSROOT "")
set(SHIMMY_ARM64_CPU cortex-a72)
load(linux-arm64)
expect_in(GOT "CMAKE_C_FLAGS_INIT=-mcpu=cortex-a72|" "a port names its processor")
expect_in(GOT "PKG_CONFIG_LIBDIR=/usr/lib/aarch64-linux-gnu/pkgconfig:/usr/share/pkgconfig|" "the arm64 packages alone")
expect_in(GOT "PKG_CONFIG_SYSROOT_DIR=|" "no sysroot is named")
set(SHIMMY_ARM64_SYSROOT "${fixtures}/none")
load(linux-arm64)
expect_in(REFUSED "holds no usr folder" "a sysroot that is not there is refused")
expect_in(REFUSED "holds no lib folder" "a sysroot without its lib link is refused")

# Android: our programs in place of those the NDK file names, and the overlay on the link alone.
set(ANDROID_NDK "${fixtures}/ndk")
set(CMAKE_BINARY_DIR /build)
set(CMAKE_HOST_SYSTEM_NAME Linux)
set(overlay "/build/shimmy-android-resource")
set_property(GLOBAL PROPERTY READ "Pkg.Desc = Android NDK\nPkg.Revision = 29.0.14206865\nPkg.BaseRevision = 29.0.14206865\n")
set_property(GLOBAL PROPERTY LISTED "/ndk/lib/clang/21/lib")
load(android-ndk)
expect_nothing_refused("the Android toolchain loads")
foreach(line "CMAKE_C_COMPILER=/llvm/clang|" "CMAKE_CXX_COMPILER=/llvm/clang++|" "CMAKE_AR=/llvm/llvm-ar|"
             "CMAKE_RANLIB=/llvm/llvm-ranlib|" "CMAKE_STRIP=/llvm/llvm-strip|" "ANDROID_ABI=arm64-v8a|"
             "ANDROID_PLATFORM=android-26|" "ANDROID_ARM_MODE=thumb|" "CMAKE_C_FLAGS=-ndk -Qunused-arguments|"
             "CMAKE_CXX_FLAGS=-ndk -Qunused-arguments -stdlib=libc++|"
             "VARIABLES=ANDROID_ABI;ANDROID_NDK;SHIMMY_ANDROID_NDK_REVISION;SHIMMY_LLVM_MAJOR;SHIMMY_LLVM_BIN_DIR|")
    expect_in(GOT "${line}" "the Android toolchain")
endforeach()
foreach(kind EXE SHARED MODULE)
    string(CONCAT line "CMAKE_${kind}_LINKER_FLAGS=-ndk -resource-dir=\"${overlay}\" --rtlib=compiler-rt"
        " --unwindlib=libunwind -fuse-ld=lld -Wl,-z,max-page-size=16384|")
    expect_in(GOT "${line}" "the ${kind} link names the runtime of the NDK and 16 KiB pages")
endforeach()
expect_in(TOUCHED "CREATE_LINK ${root}/include ${overlay}/include SYMBOLIC" "the headers of our Clang")
expect_in(TOUCHED "CREATE_LINK /ndk/lib/clang/21/lib ${overlay}/lib SYMBOLIC" "the runtime of the NDK")

set(ANDROID_ABI armeabi-v7a)
set(ANDROID_PLATFORM android-29)
set(ANDROID_ARM_MODE arm)
set(SHIMMY_ANDROID_NDK_REVISION 28.2.13676358)
load(android-ndk)
expect_in(REFUSED "is revision 29.0.14206865" "another NDK is refused")
foreach(line "ANDROID_ABI=armeabi-v7a|" "ANDROID_PLATFORM=android-29|" "ANDROID_ARM_MODE=arm|")
    expect_in(GOT "${line}" "a port chooses its Android target")
endforeach()
set(SHIMMY_ANDROID_NDK_REVISION 29.0.14206865)
set_property(GLOBAL PROPERTY LISTED "/ndk/lib/clang/20/lib;/ndk/lib/clang/21/lib")
load(android-ndk)
expect_in(REFUSED "needs one folder" "an NDK with two runtimes is refused")
set(ANDROID_NDK "${fixtures}/ndk-unnamed")
load(android-ndk)
expect_in(REFUSED "No Android NDK stands at" "a folder that is no NDK is refused")

# The strip tool of an APK: the newest LLVM first when no NDK holds one.
set_property(GLOBAL PROPERTY PROGRAM /llvm/llvm-strip-23)
function(_shimmy_apk_sdk prefix out)
    set(${out} "" PARENT_SCOPE)
endfunction()
foreach(variable ANDROID_NDK_HOME ANDROID_NDK_ROOT ANDROID_NDK)
    unset(ENV{${variable}})
endforeach()
_shimmy_apk_find_strip(APK strip)
set_property(GLOBAL PROPERTY GOT "${strip}|")
expect_in(GOT "/llvm/llvm-strip-23|" "the strip tool is answered")
expect_in(SEARCHED "llvm-strip-23;llvm-strip-22;llvm-strip-21;llvm-strip-20;llvm-strip-19;llvm-strip-18;llvm-strip-17"
    "the newest strip tool comes first")
