# SPDX-License-Identifier: MIT
# Packs and unpacks a file with the shimmy_payload command line and compares the result.
#   cmake -DTOOL=<shimmy_payload> -DSAMPLE=<file> -DWORK=<scratch dir> -P shimmy_payload_cli_test.cmake
cmake_minimum_required(VERSION 3.16)
if(NOT TOOL OR NOT SAMPLE OR NOT WORK)
    message(FATAL_ERROR "Pass -DTOOL, -DSAMPLE and -DWORK")
endif()
file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}")

function(run_ok)
    execute_process(COMMAND ${ARGN} RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(NOT rc EQUAL 0)
        message(FATAL_ERROR "failed (${rc}): ${ARGN}\n${out}${err}")
    endif()
endfunction()

function(run_refused)
    execute_process(COMMAND ${ARGN} RESULT_VARIABLE rc OUTPUT_QUIET ERROR_QUIET)
    if(rc EQUAL 0)
        message(FATAL_ERROR "expected a refusal: ${ARGN}")
    endif()
endfunction()

run_ok("${TOOL}" pack "${SAMPLE}" "${WORK}/sample.gz")
run_ok("${TOOL}" pack "${SAMPLE}" "${WORK}/again.gz")
execute_process(COMMAND "${CMAKE_COMMAND}" -E compare_files "${WORK}/sample.gz" "${WORK}/again.gz" RESULT_VARIABLE same)
if(NOT same EQUAL 0)
    message(FATAL_ERROR "packing twice gave different bytes")
endif()
file(SIZE "${SAMPLE}" raw_size)
file(SIZE "${WORK}/sample.gz" packed_size)
if(NOT packed_size LESS raw_size)
    message(FATAL_ERROR "the packed file (${packed_size}) is not smaller than the source (${raw_size})")
endif()
run_ok("${TOOL}" unpack "${WORK}/sample.gz" "${WORK}/sample.out")
run_ok("${CMAKE_COMMAND}" -E compare_files "${SAMPLE}" "${WORK}/sample.out")
find_program(GZIP gzip)
if(GZIP)
    run_ok("${GZIP}" -t "${WORK}/sample.gz")
endif()

# A stream that is not gzip, a limit below the size and a missing input are refused. The unit test
# covers truncated and damaged streams.
file(WRITE "${WORK}/garbage.gz" "this is not a gzip stream\n")
run_refused("${TOOL}" unpack "${WORK}/garbage.gz" "${WORK}/garbage.out")
run_refused("${TOOL}" unpack "${WORK}/sample.gz" "${WORK}/small.out" 100)
run_refused("${TOOL}" pack "${WORK}/missing.bin" "${WORK}/missing.gz")
message(STATUS "shimmy_payload command line ok: ${raw_size} -> ${packed_size} bytes")
