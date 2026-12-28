# SPDX-License-Identifier: MIT
# MoTech at one pinned commit: the controller table the runtime reads and the lint profile the build
# takes. A game that already defines motech_prompt before Shimmy keeps its own, and
# FETCHCONTENT_SOURCE_DIR_MOTECH names a local checkout for an offline build.
include_guard(GLOBAL)
include("${CMAKE_CURRENT_LIST_DIR}/ShimmyBuildCache.cmake")
if(NOT TARGET motech_prompt)
    include(FetchContent)
    set(shimmy_motech_pin fe45912e08da3e8a160b0fde3f92299f28e15c0b)
    set(MOTECH_BUILD_TESTS OFF)
    # The CMake project of MoTech loads its lint profile, which takes Clang 23 alone. Emscripten brings
    # its own Clang, so a browser build fetches the sources without that project: include/ holds no
    # CMakeLists.txt, and the one library Shimmy links is made here.
    set(shimmy_motech_project)
    if(EMSCRIPTEN)
        set(shimmy_motech_project SOURCE_SUBDIR include)
    endif()
    FetchContent_Declare(motech
        GIT_REPOSITORY https://github.com/MoAttic/MoTech.git
        GIT_TAG ${shimmy_motech_pin}
        ${shimmy_motech_project}
        EXCLUDE_FROM_ALL)
    # Only the first configure of a pin needs the network. Later ones read the tree it left.
    set(shimmy_motech_record "${FETCHCONTENT_BASE_DIR}/motech-src.pin")
    set(shimmy_motech_have)
    if(EXISTS "${shimmy_motech_record}" AND IS_DIRECTORY "${FETCHCONTENT_BASE_DIR}/motech-src")
        file(READ "${shimmy_motech_record}" shimmy_motech_have)
    endif()
    if(shimmy_motech_have STREQUAL shimmy_motech_pin)
        set(FETCHCONTENT_FULLY_DISCONNECTED ON)
    endif()
    set(CMAKE_DISABLE_PRECOMPILE_HEADERS ON)
    FetchContent_MakeAvailable(motech)
    unset(CMAKE_DISABLE_PRECOMPILE_HEADERS)
    unset(FETCHCONTENT_FULLY_DISCONNECTED)
    if(NOT FETCHCONTENT_SOURCE_DIR_MOTECH)
        file(WRITE "${shimmy_motech_record}" "${shimmy_motech_pin}")
    endif()
    if(EMSCRIPTEN)
        add_library(motech_prompt STATIC
            "${motech_SOURCE_DIR}/src/prompt/prompt.c"
            "${motech_SOURCE_DIR}/src/prompt/controller_types.c"
            "${motech_SOURCE_DIR}/src/seat/seat.c")
        target_include_directories(motech_prompt PUBLIC "${motech_SOURCE_DIR}/include")
        target_link_libraries(motech_prompt PUBLIC m)
        target_compile_options(motech_prompt PRIVATE -fno-lto)
    else()
        shimmy_third_party_no_lto("${motech_SOURCE_DIR}")
    endif()
endif()
if(NOT WIN32 AND NOT EMSCRIPTEN)
    get_target_property(shimmy_motech_dir motech_prompt SOURCE_DIR)
    include("${shimmy_motech_dir}/cmake/MoTechSafety.cmake")
endif()
