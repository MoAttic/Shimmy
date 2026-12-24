# SPDX-License-Identifier: MIT
execute_process(COMMAND "${NM}" "${ARCHIVE}" RESULT_VARIABLE status OUTPUT_VARIABLE symbols)
if(NOT status EQUAL 0 OR symbols STREQUAL "")
    message(FATAL_ERROR "ShimmyCheckNoSDL: ${NM} cannot list ${ARCHIVE} (${status}). Fix: build it first.")
endif()
string(REGEX MATCH "SDL_[A-Za-z0-9_]+" sdl_symbol "${symbols}")
if(sdl_symbol)
    message(FATAL_ERROR "ShimmyCheckNoSDL: ${ARCHIVE} names ${sdl_symbol}. Fix: keep SDL in the runtime library.")
endif()
