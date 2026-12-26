# SPDX-License-Identifier: MIT
# MoTech at one pinned commit: the controller table the runtime reads and the lint profile the build
# takes. A game that already defines motech_prompt before Shimmy keeps its own, and
# FETCHCONTENT_SOURCE_DIR_MOTECH names a local checkout for an offline build.
include_guard(GLOBAL)
if(NOT TARGET motech_prompt)
    include(FetchContent)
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
        GIT_TAG f88b26039217dd9a221a99e058a0ce70940b0a7d
        ${shimmy_motech_project}
        EXCLUDE_FROM_ALL)
    FetchContent_MakeAvailable(motech)
    if(EMSCRIPTEN)
        add_library(motech_prompt STATIC
            "${motech_SOURCE_DIR}/src/prompt/prompt.c"
            "${motech_SOURCE_DIR}/src/prompt/controller_types.c"
            "${motech_SOURCE_DIR}/src/seat/seat.c")
        target_include_directories(motech_prompt PUBLIC "${motech_SOURCE_DIR}/include")
        target_link_libraries(motech_prompt PUBLIC m)
    endif()
endif()
if(NOT WIN32 AND NOT EMSCRIPTEN)
    get_target_property(shimmy_motech_dir motech_prompt SOURCE_DIR)
    include("${shimmy_motech_dir}/cmake/MoTechSafety.cmake")
endif()
