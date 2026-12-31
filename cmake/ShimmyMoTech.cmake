# SPDX-License-Identifier: MIT
# MoTech at one pinned commit, for the lint profile that the host builds take and for the host contracts
# that shimmy_runtime fills. No other Shimmy library links it.
# A game that already defines motech_contracts before Shimmy keeps its own MoTech, and
# FETCHCONTENT_SOURCE_DIR_MOTECH names a local checkout for an offline build.
include_guard(GLOBAL)
include("${CMAKE_CURRENT_LIST_DIR}/ShimmyBuildCache.cmake")
if(NOT TARGET motech_contracts)
    include("${CMAKE_CURRENT_LIST_DIR}/pinned_source.cmake")
    set(shimmy_motech_pin d647687ae7ee9e2e5b7baeefb9fd210e510cf88e)
    set(MOTECH_BUILD_TESTS OFF)
    pinned_source(MoTech https://github.com/MoAttic/MoTech.git ${shimmy_motech_pin})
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
    shimmy_third_party_no_lto("${motech_SOURCE_DIR}")
endif()
get_target_property(shimmy_motech_dir motech_contracts SOURCE_DIR)
include("${shimmy_motech_dir}/cmake/MoTechSafety.cmake")
