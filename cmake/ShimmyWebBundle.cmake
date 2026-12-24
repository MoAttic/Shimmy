# SPDX-License-Identifier: MIT
#
# A browser bundle for a port built with Emscripten. The port keeps its tree free of JavaScript
# and HTML: this file owns the page and the host module web/shimmy-host.mjs.
# Threads and OPFS need a cross-origin isolated server. emrun of the Emscripten SDK is one.
#
#   shimmy_add_web_bundle(TARGET game
#       [TITLE "Game"]             page title
#       [GRAPHICS webgpu webgl2]   the APIs the port can draw with, best first
#       [INBOX_ACCEPT ".sav,.zip"] file types the drop zone takes; leave out for no drop zone
#       [CHUNK_MIB 4]              File.slice chunk size
#       [INITIAL_MEMORY_MIB 256]
#       [PRELOAD_DIR dir])         a folder packed into /data with --preload-file
#
# The bundle lands in <build>/web/<TARGET>/ as index.html, shimmy-host.mjs, <TARGET>.mjs and <TARGET>.wasm.

# A global property, since a port that adds Shimmy as a subdirectory sees the function but no variable.
set_property(GLOBAL PROPERTY SHIMMY_WEB_DIR "${CMAKE_CURRENT_LIST_DIR}/web")
function(shimmy_add_web_bundle)
    cmake_parse_arguments(WB "" "TARGET;TITLE;INBOX_ACCEPT;CHUNK_MIB;INITIAL_MEMORY_MIB;PRELOAD_DIR" "GRAPHICS" ${ARGN})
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
    if(NOT WB_GRAPHICS)
        set(WB_GRAPHICS webgpu webgl2)
    endif()
    foreach(api IN LISTS WB_GRAPHICS)
        if(NOT api MATCHES "^(webgpu|webgl2)$")
            message(FATAL_ERROR "shimmy_add_web_bundle: GRAPHICS takes webgpu and webgl2, not ${api}")
        endif()
    endforeach()
    if(NOT WB_CHUNK_MIB)
        set(WB_CHUNK_MIB 4)
    endif()
    if(NOT WB_INITIAL_MEMORY_MIB)
        set(WB_INITIAL_MEMORY_MIB 256)
    endif()

    string(REPLACE "&" "&amp;" SHIMMY_WEB_TITLE "${WB_TITLE}")
    string(REPLACE "<" "&lt;" SHIMMY_WEB_TITLE "${SHIMMY_WEB_TITLE}")
    string(REPLACE ";" "\", \"" SHIMMY_WEB_GRAPHICS "${WB_GRAPHICS}")
    set(SHIMMY_WEB_GRAPHICS "[\"${SHIMMY_WEB_GRAPHICS}\"]")
    set(SHIMMY_WEB_INBOX "null")
    if(WB_INBOX_ACCEPT)
        if(NOT WB_INBOX_ACCEPT MATCHES "^[.][A-Za-z0-9]+(,[.][A-Za-z0-9]+)*$")
            message(FATAL_ERROR "shimmy_add_web_bundle: INBOX_ACCEPT is a list such as .sav,.zip")
        endif()
        math(EXPR chunk_bytes "${WB_CHUNK_MIB} * 1024 * 1024")
        set(SHIMMY_WEB_INBOX "{ accept: \"${WB_INBOX_ACCEPT}\", chunkBytes: ${chunk_bytes} }")
    endif()

    get_property(web_dir GLOBAL PROPERTY SHIMMY_WEB_DIR)
    set(bundle_dir "${CMAKE_BINARY_DIR}/web/${WB_TARGET}")
    configure_file("${web_dir}/shell.html.in" "${bundle_dir}/index.html" @ONLY)
    configure_file("${web_dir}/shimmy-host.mjs" "${bundle_dir}/shimmy-host.mjs" COPYONLY)

    set_target_properties(${WB_TARGET} PROPERTIES
        OUTPUT_NAME ${WB_TARGET}
        SUFFIX ".mjs"
        RUNTIME_OUTPUT_DIRECTORY "${bundle_dir}")
    # Threads are what the OPFS backend of WASMFS runs on, so every object builds with them.
    target_compile_options(${WB_TARGET} PRIVATE -pthread)
    target_link_options(${WB_TARGET} PRIVATE
        -pthread
        -sENVIRONMENT=web,worker
        -sMODULARIZE=1
        -sEXPORT_ES6=1
        -sWASMFS=1
        -sFORCE_FILESYSTEM=1
        -sPTHREAD_POOL_SIZE=4
        -sALLOW_MEMORY_GROWTH=1
        -sINITIAL_MEMORY=${WB_INITIAL_MEMORY_MIB}MB
        -sMIN_WEBGL_VERSION=2
        -sMAX_WEBGL_VERSION=2
        "-sEXPORTED_RUNTIME_METHODS=['ENV','FS','ccall']"
        "-sEXPORTED_FUNCTIONS=['_main','_shimmy_files_upload_done','_shimmy_video_host_resized']")
    if(WB_PRELOAD_DIR)
        target_link_options(${WB_TARGET} PRIVATE --preload-file "${WB_PRELOAD_DIR}@/data")
    endif()
endfunction()
