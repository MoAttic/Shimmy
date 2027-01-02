# SPDX-License-Identifier: MIT
# Android build with Clang and lld of the one LLVM release against the sysroot of an Android NDK:
#   cmake -B build-android -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/android-ndk.cmake -DANDROID_NDK=<folder>
# The NDK gives its Bionic headers and libraries, its libc++, libunwind and compiler runtime. Its own Clang never runs.
#
#   ANDROID_NDK                   the NDK, by default the one of the environment variable ANDROID_NDK_HOME
#   SHIMMY_ANDROID_NDK_REVISION   the Pkg.Revision the NDK must have, 29.0.14206865 by default
#   ANDROID_ABI                   arm64-v8a (the default), armeabi-v7a, x86_64 or x86
#   ANDROID_PLATFORM              the oldest API level, android-26 by default
#   ANDROID_ARM_MODE              thumb (the default) or arm, read for armeabi-v7a alone
#   ANDROID_STL                   c++_static by default
#   SHIMMY_LLVM_MAJOR and SHIMMY_LLVM_BIN_DIR   see cmake/ShimmyLlvm.cmake
include("${CMAKE_CURRENT_LIST_DIR}/../ShimmyLlvm.cmake")
set(SHIMMY_ANDROID_NDK_REVISION 29.0.14206865 CACHE STRING "Revision of the Android NDK")
if(NOT ANDROID_NDK)
    set(ANDROID_NDK "$ENV{ANDROID_NDK_HOME}")
endif()
if(NOT EXISTS "${ANDROID_NDK}/source.properties")
    message(FATAL_ERROR "No Android NDK stands at '${ANDROID_NDK}'. Fix: set ANDROID_NDK_HOME or ANDROID_NDK.")
endif()
file(READ "${ANDROID_NDK}/source.properties" shimmy_ndk_properties)
string(REGEX MATCH "Pkg\\.Revision *= *([0-9.]+)" shimmy_ndk_line "${shimmy_ndk_properties}")
if(NOT "${CMAKE_MATCH_1}" STREQUAL SHIMMY_ANDROID_NDK_REVISION)
    message(FATAL_ERROR "The Android NDK at ${ANDROID_NDK} is revision ${CMAKE_MATCH_1}, and this build takes "
        "${SHIMMY_ANDROID_NDK_REVISION}. Fix: install that one, or name yours in SHIMMY_ANDROID_NDK_REVISION.")
endif()
set(ANDROID_ABI arm64-v8a CACHE STRING "Android ABI")
set(ANDROID_PLATFORM android-26 CACHE STRING "Oldest Android API level")
set(ANDROID_ARM_MODE thumb CACHE STRING "Instruction set of armeabi-v7a, thumb or arm")
set(ANDROID_STL c++_static CACHE STRING "C++ runtime")

shimmy_find_llvm_tool(shimmy_android_clang clang REQUIRED)
shimmy_find_llvm_tool(shimmy_android_clangxx clang++ REQUIRED)
shimmy_find_llvm_tool(shimmy_android_ar llvm-ar REQUIRED)
shimmy_find_llvm_tool(shimmy_android_ranlib llvm-ranlib REQUIRED)
shimmy_find_llvm_tool(shimmy_android_strip llvm-strip REQUIRED)
shimmy_find_llvm_tool(shimmy_android_lld ld.lld REQUIRED)
# The NDK writes these three into the cache only when they are not there.
set(CMAKE_AR "${shimmy_android_ar}" CACHE FILEPATH "Archiver")
set(CMAKE_RANLIB "${shimmy_android_ranlib}" CACHE FILEPATH "Ranlib")
set(CMAKE_STRIP "${shimmy_android_strip}" CACHE FILEPATH "Strip")

# The resource folder of our Clang has its headers and no Android runtime library. This overlay keeps those headers
# and takes the compiler runtime and libunwind of the NDK.
if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Darwin")
    set(shimmy_ndk_host darwin-x86_64)
else()
    set(shimmy_ndk_host linux-x86_64)
endif()
file(GLOB shimmy_ndk_runtime "${ANDROID_NDK}/toolchains/llvm/prebuilt/${shimmy_ndk_host}/lib/clang/*/lib")
list(LENGTH shimmy_ndk_runtime shimmy_ndk_runtime_count)
if(NOT shimmy_ndk_runtime_count EQUAL 1)
    message(FATAL_ERROR "The Android NDK at ${ANDROID_NDK} needs one folder "
        "toolchains/llvm/prebuilt/${shimmy_ndk_host}/lib/clang/*/lib and has '${shimmy_ndk_runtime}'.")
endif()
execute_process(COMMAND "${shimmy_android_clang}" -no-canonical-prefixes -print-resource-dir
    OUTPUT_VARIABLE shimmy_llvm_resource OUTPUT_STRIP_TRAILING_WHITESPACE RESULT_VARIABLE shimmy_llvm_resource_status)
if(NOT shimmy_llvm_resource_status EQUAL 0 OR NOT IS_DIRECTORY "${shimmy_llvm_resource}/include")
    message(FATAL_ERROR "${shimmy_android_clang} has no headers in its resource folder '${shimmy_llvm_resource}'. "
        "Fix: install the headers of LLVM ${SHIMMY_LLVM_MAJOR}.")
endif()
set(shimmy_android_resource "${CMAKE_BINARY_DIR}/shimmy-android-resource")
file(MAKE_DIRECTORY "${shimmy_android_resource}")
file(CREATE_LINK "${shimmy_llvm_resource}/include" "${shimmy_android_resource}/include" SYMBOLIC)
file(CREATE_LINK "${shimmy_ndk_runtime}" "${shimmy_android_resource}/lib" SYMBOLIC)

include("${ANDROID_NDK}/build/cmake/android.toolchain.cmake")
# The NDK file just named its own Clang, so ours is set after it.
set(CMAKE_C_COMPILER "${shimmy_android_clang}")
set(CMAKE_CXX_COMPILER "${shimmy_android_clangxx}")
set(CMAKE_ASM_COMPILER "${shimmy_android_clang}")
# The Clang of the NDK defaults to compiler-rt, libunwind and libc++, and ours to the gcc runtime, so each is named.
# Only the link names the overlay: a path of the build tree in a compile flag would give every tree its own ccache
# entries. Devices with 16 KiB pages load only libraries whose segments are aligned to them.
string(APPEND CMAKE_C_FLAGS " -Qunused-arguments")
string(APPEND CMAKE_CXX_FLAGS " -Qunused-arguments -stdlib=libc++")
foreach(shimmy_android_kind EXE SHARED MODULE)
    string(APPEND CMAKE_${shimmy_android_kind}_LINKER_FLAGS " -resource-dir=\"${shimmy_android_resource}\""
        " --rtlib=compiler-rt --unwindlib=libunwind -fuse-ld=lld -Wl,-z,max-page-size=16384")
endforeach()
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES ANDROID_NDK SHIMMY_ANDROID_NDK_REVISION SHIMMY_LLVM_MAJOR
    SHIMMY_LLVM_BIN_DIR)
