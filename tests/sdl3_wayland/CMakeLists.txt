# SPDX-License-Identifier: MIT
# A port shaped consumer of Shimmy, built by test_shimmy_sdl3_wayland through ctest --build-and-test.
# It adds Shimmy with FetchContent_MakeAvailable as a port does, then checks what the port sees:
# SHIMMY_LINUX_DEB_RECOMMENDS in its own scope, the audio back ends of shimmy_configure_lean_sdl3,
# and shimmy_patch_sdl3_wayland on a stand in SDL3 target built from sdl/, which keeps the pinned
# SDL3 lookup text. No SDL3 checkout is needed.
cmake_minimum_required(VERSION 3.25)
project(ShimmySDL3WaylandFixture LANGUAGES C)

if(NOT SHIMMY_SOURCE_DIR)
    message(FATAL_ERROR "Pass -DSHIMMY_SOURCE_DIR=<the Shimmy checkout>.")
endif()
set(CMAKE_C_STANDARD 23)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(SHIMMY_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SHIMMY_BUILD_ANDROID_TESTS OFF CACHE BOOL "" FORCE)

include(FetchContent)
FetchContent_Declare(shimmy SOURCE_DIR "${SHIMMY_SOURCE_DIR}")
FetchContent_MakeAvailable(shimmy)

set(failure "test_shimmy_sdl3_wayland:")

# The Recommends line reaches the port scope with no extra step.
set(expected_recommends
    "libx11-6, libwayland-client0, libwayland-cursor0, libwayland-egl1, libxkbcommon0, libpipewire-0.3-0t64 | libpipewire-0.3-0, libpulse0 | libasound2t64, libdbus-1-3, xdg-desktop-portal")
if(NOT "${SHIMMY_LINUX_DEB_RECOMMENDS}" STREQUAL "${expected_recommends}")
    message(FATAL_ERROR "${failure} SHIMMY_LINUX_DEB_RECOMMENDS is '${SHIMMY_LINUX_DEB_RECOMMENDS}' in the port scope.")
endif()
# The lean SDL3 build loads PipeWire and PulseAudio at run time, over a stale cache too.
foreach(opt SDL_PIPEWIRE SDL_PIPEWIRE_SHARED SDL_PULSEAUDIO SDL_PULSEAUDIO_SHARED)
    set(${opt} OFF CACHE BOOL "" FORCE)
endforeach()
shimmy_configure_lean_sdl3(KEEP SDL_PULSEAUDIO_SHARED)
foreach(opt SDL_PIPEWIRE SDL_PIPEWIRE_SHARED SDL_PULSEAUDIO)
    if(NOT "$CACHE{${opt}}" STREQUAL "ON")
        message(FATAL_ERROR "${failure} shimmy_configure_lean_sdl3 left ${opt} '$CACHE{${opt}}'.")
    endif()
endforeach()
if(NOT "$CACHE{SDL_PULSEAUDIO_SHARED}" STREQUAL "OFF")
    message(FATAL_ERROR "${failure} shimmy_configure_lean_sdl3 changed the kept SDL_PULSEAUDIO_SHARED.")
endif()
if(NOT COMMAND shimmy_patch_sdl3_wayland)
    message(FATAL_ERROR "${failure} shimmy_patch_sdl3_wayland is not callable from the port.")
endif()

# The payload packer of a cross build finds its sources from the port scope.
get_property(payload_root GLOBAL PROPERTY SHIMMY_PAYLOAD_ROOT)
if(NOT EXISTS "${payload_root}/tools/shimmy_payload.c")
    message(FATAL_ERROR "${failure} the payload packer sources are not under '${payload_root}'.")
endif()

set(fixture_sdl "${CMAKE_CURRENT_SOURCE_DIR}/sdl")
set(original "${fixture_sdl}/src/video/wayland/SDL_waylandevents.c")

if(SHIMMY_FIXTURE_DRIFT)
    # A new SDL3 pin that changed the lookup must stop the configure.
    file(READ "${original}" code)
    string(REPLACE "const xkb_keysym_t *syms;" "const xkb_keysym_t *keysyms;" code "${code}")
    set(drift_source "${CMAKE_CURRENT_BINARY_DIR}/drift/src/video/wayland/SDL_waylandevents.c")
    file(WRITE "${drift_source}" "${code}")
    add_library(drift_sdl STATIC "${drift_source}")
    shimmy_patch_sdl3_wayland(TARGET drift_sdl SOURCE_DIR "${CMAKE_CURRENT_BINARY_DIR}/drift")
    message(FATAL_ERROR "${failure} a drifted lookup was patched.")
endif()

# No op: a name that is not a target, as on a build without SDL3 from source.
shimmy_patch_sdl3_wayland(TARGET missing_sdl SOURCE_DIR "${fixture_sdl}")

# No op: an SDL target without the Wayland source, as on Windows, Android or X11 only builds.
add_library(x11_only_sdl STATIC sdl/src/SDL_fixture_other.c)
get_target_property(before x11_only_sdl SOURCES)
shimmy_patch_sdl3_wayland(TARGET x11_only_sdl SOURCE_DIR "${fixture_sdl}"
    BINARY_DIR "${CMAKE_CURRENT_BINARY_DIR}/no-op")
get_target_property(after x11_only_sdl SOURCES)
if(NOT "${before}" STREQUAL "${after}")
    message(FATAL_ERROR "${failure} the X11 only target's sources changed to '${after}'.")
endif()
if(EXISTS "${CMAKE_CURRENT_BINARY_DIR}/no-op/shimmy-sdl3/SDL_waylandevents.c")
    message(FATAL_ERROR "${failure} the X11 only target produced a patched file.")
endif()

# Patch: through an alias, with a relative SOURCE_DIR and the default BINARY_DIR.
add_library(fixture_sdl STATIC sdl/src/SDL_fixture_other.c sdl/src/video/wayland/SDL_waylandevents.c)
add_library(Fixture::SDL3-static ALIAS fixture_sdl)
shimmy_patch_sdl3_wayland(TARGET Fixture::SDL3-static SOURCE_DIR sdl)
set(patched "${CMAKE_CURRENT_BINARY_DIR}/shimmy-sdl3/SDL_waylandevents.c")
get_target_property(sources fixture_sdl SOURCES)
if(NOT "${sources}" STREQUAL "sdl/src/SDL_fixture_other.c;${patched}")
    message(FATAL_ERROR "${failure} the patched target's sources are '${sources}'.")
endif()
file(READ "${patched}" patched_code)
string(FIND "${patched_code}" "if (!input->xkb.keymap || input->xkb.current_group == XKB_GROUP_INVALID) {" guard_at)
if(guard_at EQUAL -1)
    message(FATAL_ERROR "${failure} ${patched} holds no guard.")
endif()
file(READ "${original}" original_code)
string(FIND "${original_code}" "Shimmy patch" original_at)
if(NOT original_at EQUAL -1)
    message(FATAL_ERROR "${failure} the SDL source tree was written.")
endif()

# A second call finds the original source gone from the target and changes nothing.
shimmy_patch_sdl3_wayland(TARGET fixture_sdl SOURCE_DIR "${fixture_sdl}")
get_target_property(again fixture_sdl SOURCES)
if(NOT "${again}" STREQUAL "${sources}")
    message(FATAL_ERROR "${failure} a second call changed the sources to '${again}'.")
endif()

# The patched file compiles with its original relative includes and runs the guard.
add_executable(test_sdl3_wayland test_sdl3_wayland.c)
target_include_directories(test_sdl3_wayland PRIVATE "${fixture_sdl}/src/video/wayland")
target_link_libraries(test_sdl3_wayland PRIVATE fixture_sdl)
if(NOT MSVC)
    target_compile_options(fixture_sdl PRIVATE -Wall -Wextra -Werror)
    target_compile_options(test_sdl3_wayland PRIVATE -Wall -Wextra -Werror)
endif()
