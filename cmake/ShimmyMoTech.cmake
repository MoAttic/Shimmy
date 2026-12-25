# SPDX-License-Identifier: MIT
# MoTech at one pinned commit: the controller table the runtime reads. A game that already defines
# motech_prompt before Shimmy keeps its own, and FETCHCONTENT_SOURCE_DIR_MOTECH names a local
# checkout for an offline build.
include(FetchContent)
set(MOTECH_BUILD_TESTS OFF)
FetchContent_Declare(motech
    GIT_REPOSITORY https://github.com/MoAttic/MoTech.git
    GIT_TAG 72fa77f091e3c0f0c9d3b3263b578769f96fd50b
    EXCLUDE_FROM_ALL)
FetchContent_MakeAvailable(motech)
