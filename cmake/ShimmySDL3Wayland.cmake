# SPDX-License-Identifier: MIT
# Build tree fixes for a pinned SDL3 that a port builds from source. Pure CMake: no Python, no shell.
#
#   shimmy_patch_sdl3_wayland(TARGET <sdl_target> SOURCE_DIR <sdl_source_dir> [BINARY_DIR <dir>])
#       Guards the XKB lookup in SDL's Wayland keyboard enter path. A compositor can send held keys
#       on keyboard enter before the keymap or the modifiers event, and SDL then asks XKB for a
#       virtual key's symbols with a null keymap or XKB_GROUP_INVALID. The patched translation unit
#       answers SDL_SCANCODE_UNKNOWN for that key instead.
#       Only the build tree copy changes, at <dir>/shimmy-sdl3/SDL_waylandevents.c. The SDL sources
#       stay untouched, so a shared or read only FetchContent cache works. <dir> defaults to the
#       target's BINARY_DIR. Does nothing when <sdl_target> is not a target or does not compile
#       src/video/wayland/SDL_waylandevents.c (Windows, Android, X11 only builds). Stops the
#       configure when the pinned SDL changed the lookup, so a new pin gets a reviewed patch.

include_guard(GLOBAL)
include(CMakeParseArguments)

function(shimmy_patch_sdl3_wayland)
    cmake_parse_arguments(SP "" "TARGET;SOURCE_DIR;BINARY_DIR" "" ${ARGN})
    if(NOT SP_TARGET OR NOT SP_SOURCE_DIR)
        message(FATAL_ERROR "shimmy_patch_sdl3_wayland: TARGET and SOURCE_DIR are required.")
    endif()
    if(NOT TARGET ${SP_TARGET})
        return()
    endif()
    get_target_property(sdl_target ${SP_TARGET} ALIASED_TARGET)
    if(NOT sdl_target)
        set(sdl_target ${SP_TARGET})
    endif()

    get_filename_component(source_dir "${SP_SOURCE_DIR}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
    set(wayland_dir "${source_dir}/src/video/wayland")
    set(wayland_source "${wayland_dir}/SDL_waylandevents.c")
    get_target_property(sdl_sources ${sdl_target} SOURCES)
    get_target_property(target_source_dir ${sdl_target} SOURCE_DIR)
    if(NOT sdl_sources)
        return()
    endif()
    set(wayland_index -1)
    set(index 0)
    foreach(entry IN LISTS sdl_sources)
        if(NOT entry MATCHES "^\\$<")
            get_filename_component(entry "${entry}" ABSOLUTE BASE_DIR "${target_source_dir}")
            if(entry STREQUAL wayland_source)
                set(wayland_index ${index})
                break()
            endif()
        endif()
        math(EXPR index "${index} + 1")
    endforeach()
    if(wayland_index EQUAL -1)
        return()
    endif()
    if(CMAKE_VERSION VERSION_LESS 3.18)
        message(FATAL_ERROR "shimmy_patch_sdl3_wayland: needs CMake 3.18 or newer, found ${CMAKE_VERSION}.")
    endif()

    if(SP_BINARY_DIR)
        get_filename_component(binary_dir "${SP_BINARY_DIR}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_BINARY_DIR}")
    else()
        get_target_property(binary_dir ${sdl_target} BINARY_DIR)
    endif()

    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${wayland_source}")
    file(READ "${wayland_source}" wayland_code)
    set(unpatched [=[
    } else {
        const xkb_keysym_t *syms;
        if (WAYLAND_xkb_keymap_key_get_syms_by_level(]=])
    set(guarded [=[
    } else {
        // Shimmy patch: keyboard enter can carry held keys before the keymap or the modifiers.
        if (!input->xkb.keymap || input->xkb.current_group == XKB_GROUP_INVALID) {
            return SDL_SCANCODE_UNKNOWN;
        }
        const xkb_keysym_t *syms;
        if (WAYLAND_xkb_keymap_key_get_syms_by_level(]=])
    string(FIND "${wayland_code}" "${unpatched}" first_match)
    string(FIND "${wayland_code}" "${unpatched}" last_match REVERSE)
    if(first_match EQUAL -1 OR NOT first_match EQUAL last_match)
        message(FATAL_ERROR "shimmy_patch_sdl3_wayland: the pinned SDL3 Wayland scancode lookup changed. "
            "Fix: update the keyboard enter guard in Shimmy for this SDL3 pin. Source: ${wayland_source}")
    endif()
    string(REPLACE "${unpatched}" "${guarded}" wayland_code "${wayland_code}")

    set(patched_source "${binary_dir}/shimmy-sdl3/SDL_waylandevents.c")
    file(CONFIGURE OUTPUT "${patched_source}" CONTENT "@wayland_code@" @ONLY)
    # The relative includes of the original file resolve from its own folder.
    set_property(SOURCE "${patched_source}" TARGET_DIRECTORY ${sdl_target}
        PROPERTY INCLUDE_DIRECTORIES "${wayland_dir}")
    list(REMOVE_AT sdl_sources ${wayland_index})
    list(INSERT sdl_sources ${wayland_index} "${patched_source}")
    set_property(TARGET ${sdl_target} PROPERTY SOURCES "${sdl_sources}")
endfunction()
