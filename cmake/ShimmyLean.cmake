# SPDX-License-Identifier: MIT
# Lean build helpers. Pure CMake.
#
#   shimmy_lean_global()
#       Adds -ffunction-sections -fdata-sections to the C and C++ flags and the linker's dead code
#       removal (--gc-sections, or -dead_strip on Apple) to executables and shared libraries. Call it
#       before the targets exist, so a port's own code, Shimmy and a bundled SDL3 all drop what
#       nothing calls. Does nothing for MSVC, where /Gy and /OPT:REF already come with a release build.
#
#   shimmy_lean_target(<target>...)
#       The same for chosen targets only, for a project that cannot set global flags.
#
#   shimmy_strip_on_link(<target>...)
#       Strips symbols from release executables and shared libraries so no unstripped binary is packed into
#       an installer or a .run. Skips Debug and RelWithDebInfo. ELF programs strip at the link (-s). A Windows
#       program is split after the link: its symbols and debug sections go to <program>.debug beside it, for
#       crash symbolication, and the program that ships holds neither (cmake/ShimmySplitSymbols.cmake).
#
#   shimmy_configure_lean_sdl3([KEEP <SDL_OPTION>...])
#       Call before add_subdirectory or FetchContent_MakeAvailable of SDL3. It builds only what a
#       Shimmy game uses: video, audio, joystick and gamepad, haptic, HIDAPI, the Wayland, X11, Pulse,
#       ALSA, WASAPI, DirectSound, XInput, Vulkan and OpenGL paths all stay. It switches off the
#       camera, sensors, tray, dialogs, power info, GPU API, test library, tests, install rules and
#       the OSS, SNDIO, JACK and OpenVR back ends. It switches on PipeWire and the PulseAudio
#       fallback, both loaded at run time, so the game has no hard dependency on either. SDL3 builds
#       the PipeWire back end only where libpipewire-0.3-dev is installed for the target
#       architecture (x86_64, i386 or arm64). KEEP names options to leave as the cache has them.

include_guard(GLOBAL)

function(shimmy_lean_global)
    if(MSVC OR EMSCRIPTEN)
        return()
    endif()
    foreach(lang C CXX)
        string(FIND " ${CMAKE_${lang}_FLAGS} " " -ffunction-sections " at)
        if(at LESS 0)
            set(CMAKE_${lang}_FLAGS "${CMAKE_${lang}_FLAGS} -ffunction-sections -fdata-sections" PARENT_SCOPE)
        endif()
    endforeach()
    if(APPLE)
        set(gc "-Wl,-dead_strip")
    else()
        set(gc "-Wl,--gc-sections")
    endif()
    foreach(kind EXE SHARED MODULE)
        string(FIND " ${CMAKE_${kind}_LINKER_FLAGS} " " ${gc} " at)
        if(at LESS 0)
            set(CMAKE_${kind}_LINKER_FLAGS "${CMAKE_${kind}_LINKER_FLAGS} ${gc}" PARENT_SCOPE)
        endif()
    endforeach()
endfunction()

function(shimmy_lean_target)
    if(MSVC OR EMSCRIPTEN)
        return()
    endif()
    foreach(t IN LISTS ARGN)
        target_compile_options(${t} PRIVATE -ffunction-sections -fdata-sections)
        get_target_property(type ${t} TYPE)
        if(type STREQUAL "EXECUTABLE" OR type STREQUAL "SHARED_LIBRARY" OR type STREQUAL "MODULE_LIBRARY")
            if(APPLE)
                target_link_options(${t} PRIVATE -Wl,-dead_strip)
            else()
                target_link_options(${t} PRIVATE -Wl,--gc-sections)
            endif()
        endif()
    endforeach()
endfunction()

function(shimmy_strip_on_link)
    if(MSVC OR EMSCRIPTEN OR APPLE)
        return()
    endif()
    foreach(t IN LISTS ARGN)
        get_target_property(type ${t} TYPE)
        if(NOT type MATCHES "^(EXECUTABLE|SHARED_LIBRARY|MODULE_LIBRARY)$")
            continue()
        endif()
        if(WIN32)
            add_custom_command(TARGET ${t} POST_BUILD
                COMMAND "${CMAKE_COMMAND}" "-DCONFIG=$<CONFIG>" "-DBINARY=$<TARGET_FILE:${t}>"
                    "-DOBJCOPY=${CMAKE_OBJCOPY}" -P "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/ShimmySplitSymbols.cmake"
                VERBATIM)
        else()
            target_link_options(${t} PRIVATE "$<$<CONFIG:Release,MinSizeRel>:-s>")
        endif()
    endforeach()
endfunction()

function(shimmy_configure_lean_sdl3)
    include(CMakeParseArguments)
    cmake_parse_arguments(L "" "" "KEEP" ${ARGN})
    set(off
        SDL_CAMERA SDL_SENSOR SDL_TRAY SDL_DIALOG SDL_POWER SDL_GPU SDL_RENDER_GPU
        SDL_TEST_LIBRARY SDL_TESTS SDL_INSTALL SDL_INSTALL_TESTS SDL_EXAMPLES
        SDL_OSS SDL_SNDIO SDL_JACK SDL_OPENVR SDL_VIVANTE SDL_RPI)
    foreach(opt IN LISTS off)
        if(NOT opt IN_LIST L_KEEP)
            set(${opt} OFF CACHE BOOL "Shimmy lean SDL3: ${opt} is unused" FORCE)
        endif()
    endforeach()
    foreach(opt SDL_PIPEWIRE SDL_PIPEWIRE_SHARED SDL_PULSEAUDIO SDL_PULSEAUDIO_SHARED)
        if(NOT opt IN_LIST L_KEEP)
            set(${opt} ON CACHE BOOL "Shimmy lean SDL3: ${opt} is a run time audio back end" FORCE)
        endif()
    endforeach()
    # SDL3 builds a static library here: one runtime per game, linked into its executable.
    if(NOT "SDL_SHARED" IN_LIST L_KEEP)
        set(SDL_SHARED OFF CACHE BOOL "" FORCE)
        set(SDL_STATIC ON CACHE BOOL "" FORCE)
    endif()
    # Video, audio, joystick, haptic and HIDAPI keep SDL's own defaults, which are on.
endfunction()
