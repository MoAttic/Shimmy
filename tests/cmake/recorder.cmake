# SPDX-License-Identifier: MIT
# Stand-ins for the commands of a CMake script that reach outside it. A test includes the script under
# test first and this file second. From then on no program starts, no file changes and a refusal is
# recorded instead of ending the run. A test ends itself with _message, the command of CMake.

# What the next program answers.
set_property(GLOBAL PROPERTY NEXT_STATUS 0)
set_property(GLOBAL PROPERTY NEXT_OUTPUT "")

function(message mode)
    if(mode STREQUAL "FATAL_ERROR" OR mode STREQUAL "SEND_ERROR")
        set_property(GLOBAL APPEND_STRING PROPERTY REFUSED "${ARGN}\n")
    endif()
endfunction()

# Records one program run as its words joined by spaces, and answers the exit status and output set above.
function(execute_process)
    cmake_parse_arguments(P "" "RESULT_VARIABLE;OUTPUT_VARIABLE;ERROR_VARIABLE;WORKING_DIRECTORY" "COMMAND" ${ARGN})
    string(REPLACE ";" " " words "${P_COMMAND}")
    set_property(GLOBAL APPEND_STRING PROPERTY RAN "${words} [in ${P_WORKING_DIRECTORY}]\n")
    set_property(GLOBAL APPEND_STRING PROPERTY TOUCHED "run\n")
    get_property(status GLOBAL PROPERTY NEXT_STATUS)
    get_property(output GLOBAL PROPERTY NEXT_OUTPUT)
    if(P_RESULT_VARIABLE)
        set(${P_RESULT_VARIABLE} "${status}" PARENT_SCOPE)
    endif()
    if(P_OUTPUT_VARIABLE)
        set(${P_OUTPUT_VARIABLE} "${output}" PARENT_SCOPE)
    endif()
endfunction()

# Records each file command. WRITE keeps its text under the file name. Reads and listings answer the
# values a test set in the properties READ, LISTED and NEEDS.
function(file mode)
    string(REPLACE ";" " " words "${mode};${ARGN}")
    if(mode STREQUAL "WRITE")
        get_filename_component(name "${ARGV1}" NAME)
        set_property(GLOBAL PROPERTY "WROTE_${name}" "${ARGV2}")
        set_property(GLOBAL APPEND_STRING PROPERTY TOUCHED "WRITE ${ARGV1}\n")
    elseif(mode STREQUAL "SHA256")
        set(${ARGV2} "0123abcd" PARENT_SCOPE)
    elseif(mode STREQUAL "READ")
        get_property(text GLOBAL PROPERTY READ)
        set(${ARGV2} "${text}" PARENT_SCOPE)
    elseif(mode STREQUAL "GLOB" OR mode STREQUAL "GLOB_RECURSE")
        get_property(listed GLOBAL PROPERTY LISTED)
        set(${ARGV1} "${listed}" PARENT_SCOPE)
    elseif(mode STREQUAL "GET_RUNTIME_DEPENDENCIES")
        cmake_parse_arguments(D "" "RESOLVED_DEPENDENCIES_VAR;UNRESOLVED_DEPENDENCIES_VAR" "EXECUTABLES" ${ARGN})
        get_property(needs GLOBAL PROPERTY NEEDS)
        set(${D_RESOLVED_DEPENDENCIES_VAR} "${needs}" PARENT_SCOPE)
        set(${D_UNRESOLVED_DEPENDENCIES_VAR} "" PARENT_SCOPE)
    else()
        set_property(GLOBAL APPEND_STRING PROPERTY TOUCHED "${words}\n")
    endif()
endfunction()

function(configure_file input output)
    set_property(GLOBAL APPEND_STRING PROPERTY TOUCHED "configure ${input} ${output}\n")
endfunction()

# Forgets everything recorded.
function(forget)
    set_property(GLOBAL PROPERTY RAN "")
    set_property(GLOBAL PROPERTY REFUSED "")
    set_property(GLOBAL PROPERTY TOUCHED "")
    set_property(GLOBAL PROPERTY NEXT_STATUS 0)
    set_property(GLOBAL PROPERTY NEXT_OUTPUT "")
endfunction()

# Fails the test unless the text of a property holds needle.
function(expect_in property needle what)
    get_property(text GLOBAL PROPERTY ${property})
    string(FIND "${text}" "${needle}" at)
    if(at LESS 0)
        _message(FATAL_ERROR "FAIL: ${what}: ${property} lacks '${needle}':\n${text}")
    endif()
endfunction()

function(expect_not_in property needle what)
    get_property(text GLOBAL PROPERTY ${property})
    string(FIND "${text}" "${needle}" at)
    if(at GREATER_EQUAL 0)
        _message(FATAL_ERROR "FAIL: ${what}: ${property} holds '${needle}':\n${text}")
    endif()
endfunction()

function(expect_nothing_refused what)
    get_property(text GLOBAL PROPERTY REFUSED)
    if(NOT text STREQUAL "")
        _message(FATAL_ERROR "FAIL: ${what}: ${text}")
    endif()
endfunction()
