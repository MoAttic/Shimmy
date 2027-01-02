# SPDX-License-Identifier: MIT
# Debug and Release parity of the deterministic core suite: builds the unit tests of the library once as Debug and
# once as Release, whose programs are stripped as a release ships them, runs both and compares each pair with
# cmake/ShimmyCheckParity.cmake. The target shimmy_core_parity runs it, and CMAKE_BUILD_PARALLEL_LEVEL caps the
# cores of its two builds.
#
#   cmake -DSOURCE=<repository> -DWORK=<dir> [-DOPTIONS=<-Dname=value;...>] -P tests/parity/run_parity.cmake
cmake_minimum_required(VERSION 3.25)
foreach(var SOURCE WORK)
    if(NOT ${var})
        message(FATAL_ERROR "run_parity: ${var} is required")
    endif()
endforeach()

function(step)
    execute_process(COMMAND ${ARGN} RESULT_VARIABLE status)
    if(NOT status EQUAL 0)
        message(FATAL_ERROR "run_parity: ${ARGN} failed (${status})")
    endif()
endfunction()

foreach(config Debug Release)
    step("${CMAKE_COMMAND}" -S "${SOURCE}" -B "${WORK}/${config}" -DCMAKE_BUILD_TYPE=${config}
        -DSHIMMY_BUILD_GUI=OFF -DSHIMMY_BUILD_ANDROID_TESTS=OFF ${OPTIONS})
    step("${CMAKE_COMMAND}" --build "${WORK}/${config}" --target shimmy_core_suite)
endforeach()

file(STRINGS "${WORK}/Release/core-suite.txt" programs)
list(LENGTH programs count)
if(count EQUAL 0)
    message(FATAL_ERROR "run_parity: the core suite is empty")
endif()
foreach(name IN LISTS programs)
    step("${CMAKE_COMMAND}" "-DDEBUG=${WORK}/Debug/${name}" "-DRELEASE=${WORK}/Release/${name}"
        -P "${SOURCE}/cmake/ShimmyCheckParity.cmake")
endforeach()
message(STATUS "run_parity: ${count} programs behave the same in Debug and stripped Release")
