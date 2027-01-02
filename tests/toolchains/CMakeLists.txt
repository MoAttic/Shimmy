# SPDX-License-Identifier: MIT
# A port shaped C and C++ project that a file of cmake/toolchains cross builds with ThinLTO. check_binary.cmake then
# reads the program and the shared library it made. tests/cmake/project_tests.cmake runs it for each target.
#   SHIMMY_PROBE_MACHINE   the machine llvm-readobj must name
#   SHIMMY_PROBE_ALIGN     the smallest alignment of a loaded segment, or nothing
cmake_minimum_required(VERSION 3.25)
project(ShimmyToolchainProbe VERSION 1.2.3 LANGUAGES C CXX)
set(shimmy_cmake "${CMAKE_CURRENT_SOURCE_DIR}/../../cmake")
include("${shimmy_cmake}/ShimmyLlvm.cmake")
include("${shimmy_cmake}/ShimmyLinker.cmake")
include("${shimmy_cmake}/ShimmyDesktopBundle.cmake")
shimmy_require_clang()
set(CMAKE_C_STANDARD 23)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# A path of this build tree in a compile flag gives every tree its own entries in a compiler cache.
foreach(flags CMAKE_C_FLAGS CMAKE_CXX_FLAGS)
    string(FIND "${${flags}}" "${CMAKE_BINARY_DIR}" at)
    if(NOT at EQUAL -1)
        message(FATAL_ERROR "toolchain probe: ${flags} names the build tree: ${${flags}}")
    endif()
endforeach()

find_package(Threads REQUIRED)
add_library(probe_part STATIC part.c)
add_library(probe_shared SHARED shared.cpp)
add_executable(probe main.cpp)
target_link_libraries(probe PRIVATE probe_part Threads::Threads)
shimmy_thin_lto(probe_part probe_shared probe)
if(WIN32)
    shimmy_add_win32_manifest_and_icon(TARGET probe TITLE "Probe" VERSION ${PROJECT_VERSION})
    shimmy_check_win32_manifest(TARGET probe VERSION ${PROJECT_VERSION})
endif()

shimmy_find_llvm_tool(readobj llvm-readobj REQUIRED)
foreach(target probe probe_shared)
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND "${CMAKE_COMMAND}" "-DREADOBJ=${readobj}" "-DBINARY=$<TARGET_FILE:${target}>"
            "-DMACHINE=${SHIMMY_PROBE_MACHINE}" "-DALIGN=${SHIMMY_PROBE_ALIGN}"
            "-DLTO_CACHE=${SHIMMY_THINLTO_CACHE_DIR}" -P "${CMAKE_CURRENT_SOURCE_DIR}/check_binary.cmake"
        VERBATIM)
endforeach()
