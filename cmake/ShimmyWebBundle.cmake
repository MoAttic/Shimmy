# SPDX-License-Identifier: MIT
#
# A browser bundle for a port built with Emscripten. The port keeps its tree free of JavaScript
# and HTML: this file owns the generic shell page (drop zone, plain crash card, audio unlock).
# Threads and OPFS need a cross-origin isolated server. emrun of the Emscripten SDK is one.
#
#   shimmy_add_web_bundle(TARGET game
#       [TITLE "Game"]            page title
#       [PERSIST_DIR /persist]    where the port mounts OPFS with shimmy_files_persist_mount
#       [INBOX_ACCEPT ".sav,.zip"] file types the drop zone offers; leave out for no drop zone
#       [CHUNK_MIB 4]             File.slice chunk size
#       [INITIAL_MEMORY_MIB 256]
#       [PRELOAD_DIR dir])        a folder packed into /data with --preload-file
#
# The bundle lands in <build>/web/<TARGET>/ as index.html, index.js and index.wasm.

# A global property, since a port that adds Shimmy as a subdirectory sees the function but no variable.
set_property(GLOBAL PROPERTY SHIMMY_WEB_SHELL "${CMAKE_CURRENT_LIST_DIR}/web/shell.html.in")
function(shimmy_add_web_bundle)
    cmake_parse_arguments(WB "" "TARGET;TITLE;PERSIST_DIR;INBOX_ACCEPT;CHUNK_MIB;INITIAL_MEMORY_MIB;PRELOAD_DIR" "" ${ARGN})
    if(NOT EMSCRIPTEN)
        message(FATAL_ERROR "shimmy_add_web_bundle needs an Emscripten toolchain")
    endif()
    if(WB_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "shimmy_add_web_bundle: unknown arguments ${WB_UNPARSED_ARGUMENTS}")
    endif()
    if(NOT WB_TARGET OR NOT TARGET ${WB_TARGET})
        message(FATAL_ERROR "shimmy_add_web_bundle: TARGET must name an existing executable")
    endif()
    if(NOT WB_TITLE)
        set(WB_TITLE "${WB_TARGET}")
    endif()
    if(NOT WB_PERSIST_DIR)
        set(WB_PERSIST_DIR "/persist")
    endif()
    if(NOT WB_CHUNK_MIB)
        set(WB_CHUNK_MIB 4)
    endif()
    if(NOT WB_INITIAL_MEMORY_MIB)
        set(WB_INITIAL_MEMORY_MIB 256)
    endif()
    math(EXPR SHIMMY_WEB_CHUNK_BYTES "${WB_CHUNK_MIB} * 1024 * 1024")

    string(REPLACE "&" "&amp;" SHIMMY_WEB_TITLE "${WB_TITLE}")
    string(REPLACE "<" "&lt;" SHIMMY_WEB_TITLE "${SHIMMY_WEB_TITLE}")
    set(SHIMMY_WEB_PERSIST_DIR "${WB_PERSIST_DIR}")
    if(WB_INBOX_ACCEPT)
        set(SHIMMY_WEB_HAS_INBOX "true")
        set(SHIMMY_WEB_ACCEPT "${WB_INBOX_ACCEPT}")
        string(REPLACE "," ", " SHIMMY_WEB_ACCEPT_TEXT "${WB_INBOX_ACCEPT}")
        set(SHIMMY_WEB_ACCEPT_TEXT "your ${SHIMMY_WEB_ACCEPT_TEXT} files")
    else()
        set(SHIMMY_WEB_HAS_INBOX "false")
        set(SHIMMY_WEB_ACCEPT "")
        set(SHIMMY_WEB_ACCEPT_TEXT "files")
    endif()

    set(shell "${CMAKE_CURRENT_BINARY_DIR}/shimmy-web/${WB_TARGET}/shell.html")
    get_property(shell_source GLOBAL PROPERTY SHIMMY_WEB_SHELL)
    configure_file("${shell_source}" "${shell}" @ONLY)
    set(bundle_dir "${CMAKE_BINARY_DIR}/web/${WB_TARGET}")

    set_target_properties(${WB_TARGET} PROPERTIES
        OUTPUT_NAME index
        SUFFIX ".html"
        RUNTIME_OUTPUT_DIRECTORY "${bundle_dir}"
        LINK_DEPENDS "${shell}")
    # Threads are what the OPFS backend of WASMFS runs on, so every object builds with them.
    target_compile_options(${WB_TARGET} PRIVATE -pthread)
    target_link_options(${WB_TARGET} PRIVATE
        -pthread
        -sWASMFS=1
        -sFORCE_FILESYSTEM=1
        -sPTHREAD_POOL_SIZE=4
        -sALLOW_MEMORY_GROWTH=1
        -sINITIAL_MEMORY=${WB_INITIAL_MEMORY_MIB}MB
        -sMIN_WEBGL_VERSION=2
        -sMAX_WEBGL_VERSION=2
        "-sEXPORTED_RUNTIME_METHODS=['FS','ccall','cwrap']"
        "-sEXPORTED_FUNCTIONS=['_main','_shimmy_files_upload_done']"
        --shell-file "${shell}")
    if(WB_PRELOAD_DIR)
        target_link_options(${WB_TARGET} PRIVATE --preload-file "${WB_PRELOAD_DIR}@/data")
    endif()
endfunction()
