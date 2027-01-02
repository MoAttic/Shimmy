# SPDX-License-Identifier: MIT
# The `setup` packaging driver of cmake/ShimmyWindowsPackage.cmake: the setup program of the port holds its
# payload already, so the package is that one file under its release name.
#
#   cmake -DINPUT=<setup.exe> -DOUTPUT=<package.exe> -P ShimmyPackageSetup.cmake
cmake_minimum_required(VERSION 3.25)

function(shimmy_package_setup)
    foreach(var INPUT OUTPUT)
        if(NOT ${var})
            message(FATAL_ERROR "ShimmyPackageSetup: ${var} is required")
            return()
        endif()
    endforeach()
    file(COPY_FILE "${INPUT}" "${OUTPUT}")
endfunction()

if(CMAKE_SCRIPT_MODE_FILE AND CMAKE_SCRIPT_MODE_FILE STREQUAL CMAKE_CURRENT_LIST_FILE)
    shimmy_package_setup()
endif()
