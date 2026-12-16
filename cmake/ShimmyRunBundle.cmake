# SPDX-License-Identifier: MIT
# CMake helper for building self-contained Linux .run installer bundles with shimmy_pack_run.

include(CMakeParseArguments)

function(shimmy_add_run_bundle)
    set(options)
    set(oneValueArgs TARGET OUTPUT INSTALLER GAME_BINARY GAME_ID VERSION)
    # PLUGINS are targets or files placed beside the installer (such as shimmy_backend_x11).
    set(multiValueArgs PAYLOAD PLUGINS)
    cmake_parse_arguments(RUN "${options}" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})

    if(NOT RUN_TARGET OR NOT RUN_OUTPUT OR NOT RUN_INSTALLER OR NOT RUN_GAME_BINARY)
        message(FATAL_ERROR "shimmy_add_run_bundle requires TARGET, OUTPUT, INSTALLER, and GAME_BINARY")
    endif()

    set(cmd
        $<TARGET_FILE:shimmy_pack_run>
        --output "${RUN_OUTPUT}"
        --installer $<IF:$<TARGET_EXISTS:${RUN_INSTALLER}>,$<TARGET_FILE:${RUN_INSTALLER}>,${RUN_INSTALLER}>
        --game-bin $<IF:$<TARGET_EXISTS:${RUN_GAME_BINARY}>,$<TARGET_FILE:${RUN_GAME_BINARY}>,${RUN_GAME_BINARY}>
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

    foreach(plugin IN LISTS RUN_PLUGINS)
        if(TARGET ${plugin})
            list(APPEND cmd --plugin $<TARGET_FILE:${plugin}>)
        else()
            list(APPEND cmd --plugin "${plugin}")
        endif()
        list(APPEND deps ${plugin})
    endforeach()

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
