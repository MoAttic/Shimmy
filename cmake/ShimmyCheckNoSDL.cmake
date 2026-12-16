# SPDX-License-Identifier: MIT
execute_process(COMMAND "${NM}" "${ARCHIVE}" RESULT_VARIABLE status OUTPUT_VARIABLE symbols)
if(NOT status EQUAL 0 OR symbols MATCHES "SDL_")
    message(FATAL_ERROR "Could not verify that ${ARCHIVE} is free of SDL symbols")
endif()
