# SPDX-License-Identifier: MIT
# Splits the symbols of a linked Windows program into a sidecar file and strips the program.
# shimmy_strip_on_link of cmake/ShimmyLean.cmake runs it after the link:
#
#   cmake -DCONFIG=<config> -DBINARY=<program> -DOBJCOPY=<objcopy> -P ShimmySplitSymbols.cmake
#
# Release and MinSizeRel write <program>.debug, which holds the symbol table and every debug section, and leave
# the program with neither. The code and data stay as the linker wrote them. Other configurations are left alone.
cmake_minimum_required(VERSION 3.25)

# Runs one step and stops when it fails.
function(_shimmy_split_run)
    execute_process(COMMAND ${ARGN} RESULT_VARIABLE status ERROR_VARIABLE said)
    if(NOT status EQUAL 0)
        message(FATAL_ERROR "ShimmySplitSymbols: ${ARGN} failed (${status}): ${said}")
    endif()
endfunction()

function(shimmy_split_symbols)
    foreach(var CONFIG BINARY OBJCOPY)
        if(NOT ${var})
            message(FATAL_ERROR "ShimmySplitSymbols: ${var} is required")
            return()
        endif()
    endforeach()
    if(NOT CONFIG MATCHES "^(Release|MinSizeRel)$")
        return()
    endif()
    _shimmy_split_run("${OBJCOPY}" --only-keep-debug "${BINARY}" "${BINARY}.debug")
    _shimmy_split_run("${OBJCOPY}" --strip-all "${BINARY}")
endfunction()

if(CMAKE_SCRIPT_MODE_FILE AND CMAKE_SCRIPT_MODE_FILE STREQUAL CMAKE_CURRENT_LIST_FILE)
    shimmy_split_symbols()
endif()
