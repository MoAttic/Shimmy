# SPDX-License-Identifier: MIT
# Fails unless ARCHIVE extracts into SCRATCH as one ROOT folder holding portable.txt and every
# name in EXPECT. Run with cmake -P.

foreach(var ARCHIVE SCRATCH ROOT EXPECT)
    if(NOT ${var})
        message(FATAL_ERROR "check_portable_archive: ${var} is empty. Fix: pass -D${var}=<value>.")
    endif()
endforeach()
if(NOT EXISTS "${ARCHIVE}")
    message(FATAL_ERROR "check_portable_archive: ${ARCHIVE} does not exist. Fix: build the archive target.")
endif()

file(REMOVE_RECURSE "${SCRATCH}")
file(MAKE_DIRECTORY "${SCRATCH}")
execute_process(COMMAND ${CMAKE_COMMAND} -E tar xf "${ARCHIVE}"
                WORKING_DIRECTORY "${SCRATCH}" RESULT_VARIABLE rc)
if(NOT rc EQUAL 0)
    message(FATAL_ERROR "check_portable_archive: extracting ${ARCHIVE} failed with ${rc}.")
endif()

file(GLOB top RELATIVE "${SCRATCH}" "${SCRATCH}/*")
if(NOT top STREQUAL "${ROOT}")
    message(FATAL_ERROR "check_portable_archive: top level is '${top}', want '${ROOT}'.")
endif()

file(READ "${SCRATCH}/${ROOT}/portable.txt" marker)
if(NOT marker MATCHES "^This file selects Portable mode\\.")
    message(FATAL_ERROR "check_portable_archive: portable.txt does not hold the Portable mode marker text.")
endif()

foreach(name IN LISTS EXPECT)
    if(NOT EXISTS "${SCRATCH}/${ROOT}/${name}")
        message(FATAL_ERROR "check_portable_archive: ${ROOT}/${name} is missing from ${ARCHIVE}.")
    endif()
endforeach()
message(STATUS "check_portable_archive: ${ARCHIVE} holds ${ROOT}/portable.txt and ${EXPECT}")
