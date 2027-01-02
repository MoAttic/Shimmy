# SPDX-License-Identifier: MIT
# The shared part of the mingw-w64 toolchain files, which set CMAKE_SYSTEM_PROCESSOR and SHIMMY_MINGW_TRIPLE
# and include it: Clang and lld against the posix threads runtime of the mingw gcc, linked statically, so a
# program or DLL needs no libgcc, libstdc++ or libwinpthread DLL.
#
#   SHIMMY_MINGW_GCC_DIR   the gcc folder of the posix runtime, by default the newest
#                          /usr/lib/gcc/<triple>/*-posix, which the Debian package g++-mingw-w64-<cpu>-posix lays
#   SHIMMY_LLVM_MAJOR and SHIMMY_LLVM_BIN_DIR   see cmake/ShimmyLlvm.cmake
#
# The mingw gcc packages ship a win32 and a posix variant side by side. The MinGW driver of Clang picks the win32
# one and ignores --gcc-install-dir. So every path into the posix one is named here: its start files (-B), its
# libraries (-L, searched before those of the driver), its C++ headers (-stdlib++-isystem replaces those of the
# driver) and winpthreads (-pthread).
include("${CMAKE_CURRENT_LIST_DIR}/../ShimmyLlvm.cmake")
if(NOT SHIMMY_MINGW_TRIPLE)
    message(FATAL_ERROR "mingw-w64-posix.cmake is a part of mingw-w64-x86_64.cmake and mingw-w64-i686.cmake. "
        "Fix: name one of those in CMAKE_TOOLCHAIN_FILE.")
endif()
set(CMAKE_SYSTEM_NAME Windows)
shimmy_find_llvm_tool(CMAKE_C_COMPILER clang REQUIRED)
shimmy_find_llvm_tool(CMAKE_CXX_COMPILER clang++ REQUIRED)
shimmy_find_llvm_tool(shimmy_mingw_ar llvm-ar REQUIRED)
shimmy_find_llvm_tool(shimmy_mingw_ranlib llvm-ranlib REQUIRED)
shimmy_find_llvm_tool(shimmy_mingw_lld ld.lld REQUIRED)
set(CMAKE_AR "${shimmy_mingw_ar}" CACHE FILEPATH "Archiver")
set(CMAKE_RANLIB "${shimmy_mingw_ranlib}" CACHE FILEPATH "Ranlib")
set(CMAKE_C_COMPILER_TARGET ${SHIMMY_MINGW_TRIPLE})
set(CMAKE_CXX_COMPILER_TARGET ${SHIMMY_MINGW_TRIPLE})
set(CMAKE_RC_COMPILER ${SHIMMY_MINGW_TRIPLE}-windres)

set(SHIMMY_MINGW_GCC_DIR "" CACHE PATH "Folder of the posix threads mingw gcc, empty for the newest installed")
set(shimmy_mingw_gcc_dir "${SHIMMY_MINGW_GCC_DIR}")
if(NOT shimmy_mingw_gcc_dir)
    file(GLOB shimmy_mingw_gcc_dirs "/usr/lib/gcc/${SHIMMY_MINGW_TRIPLE}/*-posix")
    if(NOT shimmy_mingw_gcc_dirs)
        message(FATAL_ERROR "No posix threads gcc of ${SHIMMY_MINGW_TRIPLE} stands under /usr/lib/gcc. "
            "Fix: install its g++ posix package, or name its folder in SHIMMY_MINGW_GCC_DIR.")
    endif()
    list(SORT shimmy_mingw_gcc_dirs COMPARE NATURAL)
    list(GET shimmy_mingw_gcc_dirs -1 shimmy_mingw_gcc_dir)
endif()
set(shimmy_mingw_cxx_dir "${shimmy_mingw_gcc_dir}/include/c++")
if(NOT EXISTS "${shimmy_mingw_cxx_dir}/${SHIMMY_MINGW_TRIPLE}/bits/c++config.h")
    message(FATAL_ERROR "${shimmy_mingw_gcc_dir} holds no C++ headers. "
        "Fix: install the g++ posix package of ${SHIMMY_MINGW_TRIPLE}.")
endif()

# Clang reports the link flags on a compile command, and the -Werror of a dependency would make that an error.
set(shimmy_mingw_flags "-Qunused-arguments -pthread -static-libgcc -B${shimmy_mingw_gcc_dir} -L${shimmy_mingw_gcc_dir}")
set(shimmy_mingw_cxx_flags "-static-libstdc++")
foreach(shimmy_mingw_include IN ITEMS "" "/${SHIMMY_MINGW_TRIPLE}" "/backward")
    string(APPEND shimmy_mingw_cxx_flags " -stdlib++-isystem ${shimmy_mingw_cxx_dir}${shimmy_mingw_include}")
endforeach()
set(CMAKE_C_FLAGS_INIT "${shimmy_mingw_flags}")
set(CMAKE_CXX_FLAGS_INIT "${shimmy_mingw_flags} ${shimmy_mingw_cxx_flags}")
foreach(shimmy_mingw_kind EXE SHARED MODULE)
    set(CMAKE_${shimmy_mingw_kind}_LINKER_FLAGS_INIT "-fuse-ld=lld -static -static-libgcc")
endforeach()

# Programs come from the build machine, headers and libraries from the mingw root.
set(CMAKE_FIND_ROOT_PATH /usr/${SHIMMY_MINGW_TRIPLE})
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES SHIMMY_LLVM_MAJOR SHIMMY_LLVM_BIN_DIR SHIMMY_MINGW_GCC_DIR)
