# SPDX-License-Identifier: MIT
# C programs that run on the build machine, the same in a native build and in a Windows, Android or arm64
# cross build. Pure CMake.
#
#   shimmy_host_compiler(<out>)
#       Answers the C compiler of the build machine: SHIMMY_HOST_CC when the port names one, or else Clang of
#       SHIMMY_LLVM_MAJOR. Never the cross compiler settings of the project.
#
#   shimmy_host_tool(<out> NAME <name> SOURCES <file.c>... [OPTIONS <flag>...] [DEPENDS <file>...])
#       Builds the program while CMake configures, at <build>/shimmy-host/<name>, and answers its path. It is
#       built again when a source, a file of DEPENDS or the command changes. DEPENDS names the headers it reads.

include_guard(GLOBAL)
include("${CMAKE_CURRENT_LIST_DIR}/ShimmyLlvm.cmake")

function(shimmy_host_compiler out)
    if(NOT SHIMMY_HOST_CC)
        shimmy_find_llvm_tool(found clang)
        if(NOT found)
            message(FATAL_ERROR "No Clang ${SHIMMY_LLVM_MAJOR} was found for the programs of the build machine. "
                "Fix: install it, or name a C23 compiler of the build machine in SHIMMY_HOST_CC.")
        endif()
        set(SHIMMY_HOST_CC "${found}" CACHE FILEPATH "C compiler of the build machine" FORCE)
    endif()
    set(${out} "${SHIMMY_HOST_CC}" PARENT_SCOPE)
endfunction()

function(shimmy_host_tool out)
    cmake_parse_arguments(PARSE_ARGV 1 arg "" "NAME" "SOURCES;OPTIONS;DEPENDS")
    if(NOT arg_NAME OR NOT arg_SOURCES OR arg_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "shimmy_host_tool takes NAME and SOURCES, got: ${ARGN}")
    endif()
    set(sources "")
    foreach(source IN LISTS arg_SOURCES)
        get_filename_component(source "${source}" ABSOLUTE)
        list(APPEND sources "${source}")
    endforeach()
    set(inputs ${sources})
    foreach(input IN LISTS arg_DEPENDS)
        get_filename_component(input "${input}" ABSOLUTE)
        list(APPEND inputs "${input}")
    endforeach()
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${inputs})

    shimmy_host_compiler(compiler)
    set(program "${CMAKE_BINARY_DIR}/shimmy-host/${arg_NAME}")
    if(CMAKE_HOST_WIN32)
        string(APPEND program ".exe")
    endif()
    set(command "${compiler}" -O2 -std=c23 -Wall -Wextra -Werror ${arg_OPTIONS} ${sources} -o "${program}.new")
    # The times of the files miss a changed command, such as an older source that joins it.
    set(built_by "")
    if(EXISTS "${program}.command")
        file(READ "${program}.command" built_by)
    endif()
    set(stale OFF)
    if(NOT built_by STREQUAL "${command}")
        set(stale ON)
    endif()
    foreach(input IN LISTS inputs)
        if("${input}" IS_NEWER_THAN "${program}")
            set(stale ON)
        endif()
    endforeach()
    if(stale)
        file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/shimmy-host")
        execute_process(COMMAND ${command} RESULT_VARIABLE status ERROR_VARIABLE said)
        if(NOT status EQUAL 0)
            message(FATAL_ERROR "shimmy_host_tool: ${arg_NAME} does not build (${status}):\n${said}")
        endif()
        file(RENAME "${program}.new" "${program}")
        file(WRITE "${program}.command" "${command}")
    endif()
    set(${out} "${program}" PARENT_SCOPE)
endfunction()
