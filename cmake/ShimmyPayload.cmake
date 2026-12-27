# SPDX-License-Identifier: MIT
# Compressed embedded payloads for installers. The payload is a deterministic gzip stream that
# include/shimmy/payload.h reads with plain C, so the installer needs no zlib and no DLL.
#
#   shimmy_compress_payload(INPUT <file> OUTPUT <file.gz>)
#       Build rule that packs <file> into <file.gz>. It runs the packer on the build machine, also
#       when the targets are cross compiled (a Linux host building a MinGW installer).
#
#   shimmy_embed_payload(TARGET <t> INPUT <file> NAME <name> FORMAT <bfd> [SECTION <sec>] [ARCH <arch>])
#       Packs <file> and links the stream into <t> with objcopy as the section <sec> (default
#       .rodata). FORMAT is the objcopy output format (pe-x86-64, elf64-x86-64) and ARCH its
#       architecture (i386:x86-64 for an x86-64 FORMAT, required for any other). The stream is named
#       after NAME with .gz appended, and the linker defines _binary_<NAME with . and - as _>_gz_start, _end and _size. The runtime
#       calls shimmy_payload_decompress on the bytes between _start and _end.

include_guard(GLOBAL)
include(CMakeParseArguments)

# A global property, since a port that adds Shimmy as a subdirectory sees the functions but no variable.
get_filename_component(_shimmy_payload_root "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
set_property(GLOBAL PROPERTY SHIMMY_PAYLOAD_ROOT "${_shimmy_payload_root}")
unset(_shimmy_payload_root)

# Answers the command that runs the packer and the target that builds it.
function(_shimmy_payload_packer out_command out_target)
    if(TARGET shimmy_payload)
        set(${out_command} "$<TARGET_FILE:shimmy_payload>" PARENT_SCOPE)
        set(${out_target} shimmy_payload PARENT_SCOPE)
        return()
    endif()
    if(NOT TARGET shimmy_payload_host)
        find_program(SHIMMY_HOST_CC NAMES cc gcc clang NO_CMAKE_FIND_ROOT_PATH)
        if(NOT SHIMMY_HOST_CC)
            message(FATAL_ERROR "shimmy_compress_payload: a cross build needs a host C compiler (cc, gcc or clang)."
                " Set SHIMMY_HOST_CC.")
        endif()
        get_property(root GLOBAL PROPERTY SHIMMY_PAYLOAD_ROOT)
        set(exe "${CMAKE_BINARY_DIR}/shimmy-host/shimmy_payload")
        add_custom_command(
            OUTPUT "${exe}"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_BINARY_DIR}/shimmy-host"
            COMMAND "${SHIMMY_HOST_CC}" -O2 -std=c23 -I "${root}/include" -o "${exe}"
                "${root}/tools/shimmy_payload_main.c" "${root}/tools/shimmy_payload.c" "${root}/src/shimmy_payload.c"
                "${root}/src/shimmy_payload_pack.c" "${root}/src/shimmy_inflate.c"
            DEPENDS "${root}/tools/shimmy_payload_main.c" "${root}/tools/shimmy_payload_cli.h"
                "${root}/tools/shimmy_payload.c" "${root}/src/shimmy_payload.c"
                "${root}/src/shimmy_payload_pack.c" "${root}/src/shimmy_inflate.c" "${root}/include/shimmy/payload.h"
            COMMENT "Building the Shimmy payload packer for the build machine"
            VERBATIM
        )
        add_custom_target(shimmy_payload_host DEPENDS "${exe}")
        set_property(GLOBAL PROPERTY SHIMMY_PAYLOAD_HOST_EXE "${exe}")
    endif()
    get_property(exe GLOBAL PROPERTY SHIMMY_PAYLOAD_HOST_EXE)
    set(${out_command} "${exe}" PARENT_SCOPE)
    set(${out_target} shimmy_payload_host PARENT_SCOPE)
endfunction()

function(shimmy_compress_payload)
    cmake_parse_arguments(P "" "INPUT;OUTPUT" "" ${ARGN})
    if(NOT P_INPUT OR NOT P_OUTPUT OR P_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "shimmy_compress_payload takes INPUT and OUTPUT, got: ${ARGN}")
    endif()
    _shimmy_payload_packer(packer packer_target)
    add_custom_command(
        OUTPUT "${P_OUTPUT}"
        COMMAND "${packer}" pack "${P_INPUT}" "${P_OUTPUT}"
        DEPENDS "${P_INPUT}" ${packer_target}
        COMMENT "Compressing payload ${P_OUTPUT}"
        VERBATIM
    )
endfunction()

function(shimmy_embed_payload)
    cmake_parse_arguments(E "" "TARGET;INPUT;NAME;SECTION;FORMAT;ARCH" "" ${ARGN})
    if(NOT E_TARGET OR NOT E_INPUT OR NOT E_NAME OR NOT E_FORMAT OR E_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "shimmy_embed_payload requires TARGET, INPUT, NAME and FORMAT, got: ${ARGN}")
    endif()
    if(NOT E_SECTION)
        set(E_SECTION .rodata)
    endif()
    if(NOT E_ARCH)
        if(NOT E_FORMAT MATCHES "x86-64$")
            message(FATAL_ERROR "shimmy_embed_payload: FORMAT ${E_FORMAT} needs ARCH, the objcopy architecture")
        endif()
        set(E_ARCH i386:x86-64)
    endif()
    set(gz "${CMAKE_CURRENT_BINARY_DIR}/${E_NAME}.gz")
    shimmy_compress_payload(INPUT "${E_INPUT}" OUTPUT "${gz}")
    # objcopy names the symbols after the file path it is given, so it runs next to the stream.
    add_custom_command(
        OUTPUT "${E_NAME}.gz.o"
        COMMAND "${CMAKE_OBJCOPY}" -I binary -O "${E_FORMAT}" -B "${E_ARCH}"
            --rename-section ".data=${E_SECTION},alloc,load,readonly,data,contents" "${E_NAME}.gz" "${E_NAME}.gz.o"
        DEPENDS "${gz}"
        WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
        VERBATIM
    )
    target_sources(${E_TARGET} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/${E_NAME}.gz.o")
endfunction()
