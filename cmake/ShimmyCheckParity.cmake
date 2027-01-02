# SPDX-License-Identifier: MIT
# Runs the Debug and the shipped Release build of a program and fails unless they behave the same: exit status,
# standard output and standard error. It prints the SHA-256 of what each printed.
#
#   cmake -DDEBUG=<program> -DRELEASE=<program> [-DARGS=<a;b>] [-DEMULATOR=<command>] -P ShimmyCheckParity.cmake
#
# EMULATOR runs a program of another system, such as wine for a Windows program.
cmake_minimum_required(VERSION 3.25)

function(shimmy_check_parity)
    foreach(var DEBUG RELEASE)
        if(NOT ${var})
            message(FATAL_ERROR "ShimmyCheckParity: ${var} is required")
            return()
        endif()
    endforeach()
    foreach(build DEBUG RELEASE)
        execute_process(COMMAND ${EMULATOR} "${${build}}" ${ARGS}
            RESULT_VARIABLE ${build}_status OUTPUT_VARIABLE ${build}_out ERROR_VARIABLE ${build}_err)
        string(SHA256 ${build}_sum "${${build}_out}\n${${build}_err}")
        message(STATUS "ShimmyCheckParity: ${${build}} exit ${${build}_status} output ${${build}_sum}")
    endforeach()
    if(NOT DEBUG_status STREQUAL RELEASE_status OR NOT DEBUG_sum STREQUAL RELEASE_sum)
        message(FATAL_ERROR "ShimmyCheckParity: ${RELEASE} does not behave as ${DEBUG}\n"
            "Debug exit ${DEBUG_status}:\n${DEBUG_out}${DEBUG_err}\n"
            "Release exit ${RELEASE_status}:\n${RELEASE_out}${RELEASE_err}")
        return()
    endif()
    # Two builds that both fail alike are no pass.
    if(NOT RELEASE_status STREQUAL "0")
        message(FATAL_ERROR "ShimmyCheckParity: both builds fail with ${RELEASE_status}:\n${RELEASE_out}${RELEASE_err}")
    endif()
endfunction()

if(CMAKE_SCRIPT_MODE_FILE AND CMAKE_SCRIPT_MODE_FILE STREQUAL CMAKE_CURRENT_LIST_FILE)
    shimmy_check_parity()
endif()
