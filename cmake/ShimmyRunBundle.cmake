# SPDX-License-Identifier: MIT
# CMake helper for building self-contained Linux .run installer bundles with shimmy_pack_run.

include(CMakeParseArguments)

function(shimmy_add_run_bundle)
    set(options)
    set(oneValueArgs TARGET OUTPUT INSTALLER GAME_BINARY GAME_ID VERSION)
    set(multiValueArgs PAYLOAD)
    cmake_parse_arguments(RUN "${options}" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})

    if(NOT RUN_TARGET OR NOT RUN_OUTPUT OR NOT RUN_INSTALLER OR NOT RUN_GAME_BINARY)
        message(FATAL_ERROR "shimmy_add_run_bundle requires TARGET, OUTPUT, INSTALLER, and GAME_BINARY")
    endif()

    # A target name or a file path, whichever the caller gave. The payload inside the .run is gzip.
    if(TARGET ${RUN_INSTALLER})
        set(installer_arg "$<TARGET_FILE:${RUN_INSTALLER}>")
    else()
        set(installer_arg "${RUN_INSTALLER}")
    endif()
    if(TARGET ${RUN_GAME_BINARY})
        set(game_arg "$<TARGET_FILE:${RUN_GAME_BINARY}>")
    else()
        set(game_arg "${RUN_GAME_BINARY}")
    endif()
    set(cmd
        $<TARGET_FILE:shimmy_pack_run>
        --output "${RUN_OUTPUT}"
        --installer "${installer_arg}"
        --game-bin "${game_arg}"
    )

    if(RUN_GAME_ID)
        list(APPEND cmd --id "${RUN_GAME_ID}")
    endif()
    if(RUN_VERSION)
        list(APPEND cmd --version "${RUN_VERSION}")
    endif()

    set(deps shimmy_pack_run)
    if(TARGET ${RUN_INSTALLER})
        list(APPEND deps ${RUN_INSTALLER})
    else()
        list(APPEND deps "${RUN_INSTALLER}")
    endif()
    if(TARGET ${RUN_GAME_BINARY})
        list(APPEND deps ${RUN_GAME_BINARY})
    else()
        list(APPEND deps "${RUN_GAME_BINARY}")
    endif()

    foreach(p IN LISTS RUN_PAYLOAD)
        list(APPEND cmd --payload "${p}")
        list(APPEND deps "${p}")
    endforeach()

    add_custom_command(
        OUTPUT "${RUN_OUTPUT}"
        COMMAND ${cmd}
        DEPENDS ${deps}
        COMMENT "Packing self-contained Shimmy .run bundle: ${RUN_OUTPUT}"
        VERBATIM
    )
    add_custom_target(${RUN_TARGET} ALL DEPENDS "${RUN_OUTPUT}")
endfunction()
