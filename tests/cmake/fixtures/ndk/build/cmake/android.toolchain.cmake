# SPDX-License-Identifier: MIT
# A stand-in for the file of the NDK, which names its own Clang and replaces the flags and the list.
set(CMAKE_C_COMPILER /ndk/clang)
set(CMAKE_CXX_COMPILER /ndk/clang++)
set(CMAKE_AR /ndk/llvm-ar CACHE FILEPATH "")
set(CMAKE_RANLIB /ndk/llvm-ranlib CACHE FILEPATH "")
set(CMAKE_STRIP /ndk/llvm-strip CACHE FILEPATH "")
foreach(flags C_FLAGS CXX_FLAGS EXE_LINKER_FLAGS SHARED_LINKER_FLAGS MODULE_LINKER_FLAGS)
    set(CMAKE_${flags} "-ndk")
endforeach()
set(CMAKE_TRY_COMPILE_PLATFORM_VARIABLES ANDROID_ABI)
