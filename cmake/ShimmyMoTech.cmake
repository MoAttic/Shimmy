# SPDX-License-Identifier: MIT
# MoTech at one pinned commit: the controller table the runtime reads and the lint profile the build
# takes. A game that already defines motech_prompt before Shimmy keeps its own, and
# FETCHCONTENT_SOURCE_DIR_MOTECH names a local checkout for an offline build.
include_guard(GLOBAL)
if(NOT TARGET motech_prompt)
    include(FetchContent)
    set(MOTECH_BUILD_TESTS OFF)
    FetchContent_Declare(motech
        GIT_REPOSITORY https://github.com/MoAttic/MoTech.git
        GIT_TAG 23d00007a6aa800201013a0ccdac89b71402ee18
        EXCLUDE_FROM_ALL)
    FetchContent_MakeAvailable(motech)
endif()
if(NOT WIN32 AND NOT EMSCRIPTEN)
    get_target_property(shimmy_motech_dir motech_prompt SOURCE_DIR)
    include("${shimmy_motech_dir}/cmake/MoTechSafety.cmake")
endif()
