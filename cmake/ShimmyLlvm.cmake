# SPDX-License-Identifier: MIT
# The one LLVM release that builds every platform. Pure CMake 3.25.
#
#   SHIMMY_LLVM_MAJOR     the release, 23 unless the port names another
#   SHIMMY_LLVM_BIN_DIR   the only folder to take its programs from, empty to search for them
#
#   shimmy_find_llvm_tool(<out> <tool> [MAJOR <major>] [REQUIRED])
#       Answers the path of clang, clang++, ld.lld, llvm-ar and the like of that release. A program of
#       another release is never answered. Without REQUIRED a missing one gives an empty string.
#
#   shimmy_require_clang()
#       Stops the configure unless the C and C++ compilers of the project are Clang of that release.

include_guard(GLOBAL)

set(SHIMMY_LLVM_MAJOR 23 CACHE STRING "LLVM release that builds every platform")
set(SHIMMY_LLVM_BIN_DIR "" CACHE PATH "Folder of the LLVM programs, empty to search for them")

# A validator of find_program. It reads shimmy_llvm_wanted of the search that calls it.
function(_shimmy_llvm_is_wanted result program)
    execute_process(COMMAND "${program}" --version OUTPUT_VARIABLE said ERROR_VARIABLE ignored RESULT_VARIABLE status)
    if(NOT status EQUAL 0 OR NOT said MATCHES "(version|LLD) ${shimmy_llvm_wanted}[.]")
        set(${result} FALSE PARENT_SCOPE)
    endif()
endfunction()

function(shimmy_find_llvm_tool out tool)
    cmake_parse_arguments(PARSE_ARGV 2 arg "REQUIRED" "MAJOR" "")
    if(arg_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "shimmy_find_llvm_tool: unknown arguments ${arg_UNPARSED_ARGUMENTS}")
    endif()
    set(shimmy_llvm_wanted "${SHIMMY_LLVM_MAJOR}")
    if(arg_MAJOR)
        set(shimmy_llvm_wanted "${arg_MAJOR}")
    endif()
    unset(shimmy_llvm_found)
    if(SHIMMY_LLVM_BIN_DIR)
        find_program(shimmy_llvm_found NAMES "${tool}-${shimmy_llvm_wanted}" "${tool}" NAMES_PER_DIR
            PATHS "${SHIMMY_LLVM_BIN_DIR}" NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH NO_CACHE
            VALIDATOR _shimmy_llvm_is_wanted)
    else()
        # The folder of the release itself comes first: there the compiler lies beside its linker and its headers.
        find_program(shimmy_llvm_found NAMES "${tool}-${shimmy_llvm_wanted}" "${tool}" NAMES_PER_DIR
            HINTS "/usr/lib/llvm-${shimmy_llvm_wanted}/bin" NO_CMAKE_FIND_ROOT_PATH NO_CACHE
            VALIDATOR _shimmy_llvm_is_wanted)
    endif()
    if(NOT shimmy_llvm_found)
        if(arg_REQUIRED)
            message(FATAL_ERROR "No ${tool} of LLVM ${shimmy_llvm_wanted} was found. "
                "Fix: install LLVM ${shimmy_llvm_wanted}, or name its folder in SHIMMY_LLVM_BIN_DIR.")
        endif()
        set(shimmy_llvm_found "")
    endif()
    set(${out} "${shimmy_llvm_found}" PARENT_SCOPE)
endfunction()

function(shimmy_require_clang)
    foreach(language C CXX)
        if(NOT CMAKE_${language}_COMPILER_LOADED)
            continue()
        endif()
        string(REGEX MATCH "^[0-9]+" major "${CMAKE_${language}_COMPILER_VERSION}")
        if(NOT CMAKE_${language}_COMPILER_ID STREQUAL "Clang" OR NOT major STREQUAL SHIMMY_LLVM_MAJOR)
            message(FATAL_ERROR "The ${language} compiler ${CMAKE_${language}_COMPILER} is "
                "${CMAKE_${language}_COMPILER_ID} ${CMAKE_${language}_COMPILER_VERSION}, and this project builds only "
                "with Clang ${SHIMMY_LLVM_MAJOR}.")
        endif()
    endforeach()
endfunction()
