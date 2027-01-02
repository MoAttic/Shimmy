# SPDX-License-Identifier: MIT
# shimmy_patch_sdl3_d3d12 on a stand in SDL3 target built from sdl/, which keeps the pinned SDL3 code it patches.
# tests/cmake/project_tests.cmake builds and runs it. No SDL3 checkout and no Windows is needed.
#   SHIMMY_FIXTURE_CASE   patched (the default), drift or unpatched
cmake_minimum_required(VERSION 3.25)
project(ShimmySdl3D3d12Fixture LANGUAGES C)
set(CMAKE_C_STANDARD 23)
set(CMAKE_C_STANDARD_REQUIRED ON)
include("${CMAKE_CURRENT_SOURCE_DIR}/../../cmake/ShimmySdl3D3d12.cmake")

set(failure "test_shimmy_sdl3_d3d12:")
set(fixture_sdl "${CMAKE_CURRENT_SOURCE_DIR}/sdl")
set(original "${fixture_sdl}/src/gpu/d3d12/SDL_gpu_d3d12.c")
file(READ "${original}" original_code)

if(SHIMMY_FIXTURE_CASE STREQUAL "drift")
    # A new SDL3 pin that changed the code must stop the configure.
    string(REPLACE "currentDescriptorIndex >= " "currentDescriptorIndex > " code "${original_code}")
    set(drift "${CMAKE_CURRENT_BINARY_DIR}/drift/src/gpu/d3d12/SDL_gpu_d3d12.c")
    file(CONFIGURE OUTPUT "${drift}" CONTENT "@code@" @ONLY)
    add_library(drift_sdl STATIC "${drift}")
    shimmy_patch_sdl3_d3d12(TARGET drift_sdl SOURCE_DIR "${CMAKE_CURRENT_BINARY_DIR}/drift")
    message(FATAL_ERROR "${failure} changed SDL3 code was patched.")
endif()

# No op: a name that is not a target, and an SDL target without the driver, as on Linux or Android.
shimmy_patch_sdl3_d3d12(TARGET missing_sdl SOURCE_DIR "${fixture_sdl}")
add_library(other_sdl STATIC "${CMAKE_CURRENT_SOURCE_DIR}/other.c")
shimmy_patch_sdl3_d3d12(TARGET other_sdl SOURCE_DIR "${fixture_sdl}" BINARY_DIR "${CMAKE_CURRENT_BINARY_DIR}/no-op")
get_target_property(sources other_sdl SOURCES)
if(NOT sources STREQUAL "${CMAKE_CURRENT_SOURCE_DIR}/other.c" OR EXISTS "${CMAKE_CURRENT_BINARY_DIR}/no-op")
    message(FATAL_ERROR "${failure} a target without the D3D12 driver was patched.")
endif()

add_library(fixture_sdl STATIC other.c sdl/src/gpu/d3d12/SDL_gpu_d3d12.c)
if(NOT SHIMMY_FIXTURE_CASE STREQUAL "unpatched")
    # Through an alias, with a relative SOURCE_DIR and the default BINARY_DIR.
    add_library(Fixture::SDL3-static ALIAS fixture_sdl)
    shimmy_patch_sdl3_d3d12(TARGET Fixture::SDL3-static SOURCE_DIR sdl)
    set(patched "${CMAKE_CURRENT_BINARY_DIR}/shimmy-sdl3/SDL_gpu_d3d12.c")
    # A second call finds the original gone from the target and changes nothing.
    shimmy_patch_sdl3_d3d12(TARGET fixture_sdl SOURCE_DIR sdl)
    get_target_property(sources fixture_sdl SOURCES)
    if(NOT sources STREQUAL "other.c;${patched}")
        message(FATAL_ERROR "${failure} the sources of the patched target are '${sources}'.")
    endif()
    file(READ "${original}" code)
    if(NOT code STREQUAL original_code)
        message(FATAL_ERROR "${failure} the SDL source tree was written.")
    endif()
endif()

add_executable(test_sdl3_d3d12 test_sdl3_d3d12.c)
target_include_directories(test_sdl3_d3d12 PRIVATE "${fixture_sdl}/src/gpu/d3d12")
target_link_libraries(test_sdl3_d3d12 PRIVATE fixture_sdl)
if(NOT MSVC)
    target_compile_options(fixture_sdl PRIVATE -Wall -Wextra -Werror)
    target_compile_options(test_sdl3_d3d12 PRIVATE -Wall -Wextra -Werror)
endif()
