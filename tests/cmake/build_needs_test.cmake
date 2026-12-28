# SPDX-License-Identifier: MIT
# The machine a build is placed on is chosen by the "linux module" lines of ci/requirements.txt, so
# they name exactly the pkg-config modules CMakeLists.txt asks for.
#   cmake -P tests/cmake/build_needs_test.cmake
cmake_minimum_required(VERSION 3.25)
get_filename_component(root "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)

set(asked)
file(STRINGS "${root}/CMakeLists.txt" calls REGEX "^ *pkg_(check_modules|get_variable)\\(")
foreach(call IN LISTS calls)
    if(call MATCHES "pkg_check_modules\\([A-Z0-9_]+ ([^)]+)\\)")
        separate_arguments(modules UNIX_COMMAND "${CMAKE_MATCH_1}")
        list(APPEND asked ${modules})
    elseif(call MATCHES "pkg_get_variable\\([A-Z0-9_]+ ([^ )]+) ")
        list(APPEND asked "${CMAKE_MATCH_1}")
    else()
        message(FATAL_ERROR "cannot read the modules of: ${call}")
    endif()
endforeach()
if(NOT asked)
    message(FATAL_ERROR "CMakeLists.txt asks for no pkg-config module, so this test reads it wrongly")
endif()

set(listed)
file(STRINGS "${root}/ci/requirements.txt" lines REGEX "^linux module ")
foreach(line IN LISTS lines)
    string(REGEX REPLACE "^linux module ([^ ]+).*$" "\\1" module "${line}")
    list(APPEND listed "${module}")
endforeach()

list(SORT asked)
list(SORT listed)
if(NOT asked STREQUAL listed)
    message(FATAL_ERROR "CMakeLists.txt asks for [${asked}] and ci/requirements.txt lists [${listed}]")
endif()
