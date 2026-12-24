# SPDX-License-Identifier: MIT
# CMake helper for building self-contained Linux .run installer bundles with shimmy_pack_run.
#
#   shimmy_add_run_bundle(TARGET <t> OUTPUT <file.run> INSTALLER <target-or-file> GAME_BINARY <target-or-file>
#                         GAME_ID <id> VERSION <version> [PAYLOAD <file-or-folder> ...])
#
# The bundle is packed again when a payload file changes, also one inside a payload folder that exists
# when CMake runs.

include(CMakeParseArguments)

function(shimmy_add_run_bundle)
    set(options)
    set(oneValueArgs TARGET OUTPUT INSTALLER GAME_BINARY GAME_ID VERSION)
    set(multiValueArgs PAYLOAD)
    cmake_parse_arguments(RUN "${options}" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})

    foreach(name IN LISTS oneValueArgs)
        if("${RUN_${name}}" STREQUAL "")
            message(FATAL_ERROR "shimmy_add_run_bundle requires ${name}")
        endif()
    endforeach()
    if(RUN_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "shimmy_add_run_bundle: unknown arguments ${RUN_UNPARSED_ARGUMENTS}")
    endif()

    # A target name or a file path, whichever the caller gave. The payload inside the .run is gzip.
    foreach(name INSTALLER GAME_BINARY)
        if(TARGET ${RUN_${name}})
            set(${name}_file "$<TARGET_FILE:${RUN_${name}}>")
        else()
            set(${name}_file "${RUN_${name}}")
        endif()
    endforeach()
    set(cmd
        $<TARGET_FILE:shimmy_pack_run>
        --output "${RUN_OUTPUT}"
        --installer "${INSTALLER_file}"
        --game-bin "${GAME_BINARY_file}"
        --id "${RUN_GAME_ID}"
        --version "${RUN_VERSION}"
    )
    set(deps shimmy_pack_run "${RUN_INSTALLER}" "${RUN_GAME_BINARY}")

    foreach(p IN LISTS RUN_PAYLOAD)
        list(APPEND cmd --payload "${p}")
        list(APPEND deps "${p}")
        if(IS_DIRECTORY "${p}")
            file(GLOB_RECURSE inside CONFIGURE_DEPENDS LIST_DIRECTORIES false "${p}/*")
            list(APPEND deps ${inside})
        endif()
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
