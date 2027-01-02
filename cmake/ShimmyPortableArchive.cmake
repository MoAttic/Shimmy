# SPDX-License-Identifier: MIT
# Packages the canonical Portable archive for a game, named like shimmy_release names it:
#
#   Windows  <Product>-<Version>-Windows-x86_64-Portable.zip
#   Linux    <Product>-<Version>-Linux-x86_64-Portable.tar.gz
#
# The archive holds four files at its top level: the clean game binary, portable.txt, README.txt
# and LICENSE. portable.txt beside the binary makes the game keep everything in that folder.
#
# Two ways in, one file:
#   include() it, then call shimmy_add_portable_archive(...) from a build.
#   cmake -DPRODUCT=... -P cmake/ShimmyPortableArchive.cmake builds one archive right now.
#
# A Windows binary passes the release gate of tools/shimmy_pe_check.h before it is packed. A direct
# `cmake -P` call names that program in PE_CHECK, and shimmy_add_portable_archive builds it.
#
# Inputs: PRODUCT, VERSION, PLATFORM (windows or linux), BINARY (file path), LICENSE (file path),
# OUTPUT_DIR, PE_CHECK (windows only), and optional README (file path, a default text is written when absent), TITLE
# (display name for the default README, defaults to PRODUCT), ARCH (x86_64 default, x86, arm64, or armv7),
# NAME_CASE (canonical, the default, or lower for names such as Game-1.2.3-linux-x86_64-portable.tar.gz) and TARGET.
#
# shimmy_add_portable_archive(TARGET t PRODUCT p VERSION v PLATFORM windows|linux
#                             BINARY file LICENSE file OUTPUT_DIR dir [README file] [TITLE text]
#                             [ARCH x86_64|x86|arm64|armv7] [NAME_CASE canonical|lower] [DEPENDS target...])
# sets <TARGET>_OUTPUT in the caller's scope to the archive path.

include_guard(GLOBAL)
cmake_policy(SET CMP0054 NEW)
include("${CMAKE_CURRENT_LIST_DIR}/ShimmyWindowsPackage.cmake")

set(SHIMMY_PORTABLE_MARKER_TEXT
"This file selects Portable mode.
Every save, setting and crash report stays in the user folder beside the game.
Delete this file to use the Standard per-user folders instead.
")

function(_shimmy_portable_normalize_arch out_var arch)
    if("${arch}" STREQUAL "")
        set(${out_var} "x86_64" PARENT_SCOPE)
        return()
    endif()
    string(TOLOWER "${arch}" arch_l)
    if(arch_l STREQUAL "x86_64" OR arch_l STREQUAL "x64" OR arch_l STREQUAL "amd64")
        set(${out_var} "x86_64" PARENT_SCOPE)
    elseif(arch_l STREQUAL "x86" OR arch_l STREQUAL "i386" OR arch_l STREQUAL "i686" OR arch_l STREQUAL "win32")
        set(${out_var} "x86" PARENT_SCOPE)
    elseif(arch_l STREQUAL "arm64" OR arch_l STREQUAL "aarch64")
        set(${out_var} "arm64" PARENT_SCOPE)
    elseif(arch_l STREQUAL "armv7" OR arch_l STREQUAL "armhf" OR arch_l STREQUAL "arm")
        set(${out_var} "armv7" PARENT_SCOPE)
    else()
        message(FATAL_ERROR "ShimmyPortableArchive: unsupported ARCH '${arch}' (expected x86_64, x86, arm64, or armv7)")
    endif()
endfunction()

# Answers the archive file name in out_var. name_case is canonical (Windows-x86_64-Portable) or
# lower (windows-x86_64-portable, the spelling a game may already use for its installers).
function(shimmy_portable_archive_name out_var product version platform name_case)
    set(arch_in "")
    if(ARGC GREATER 5)
        set(arch_in "${ARGV5}")
    endif()
    _shimmy_portable_normalize_arch(arch_norm "${arch_in}")
    string(TOLOWER "${platform}" platform_l)
    if(platform_l STREQUAL "windows")
        set(tail "Windows-${arch_norm}-Portable.zip")
    elseif(platform_l STREQUAL "linux")
        set(tail "Linux-${arch_norm}-Portable.tar.gz")
    else()
        message(FATAL_ERROR "ShimmyPortableArchive: PLATFORM must be windows or linux, not '${platform}'")
    endif()
    if("${name_case}" STREQUAL "lower")
        string(TOLOWER "${tail}" tail)
    elseif(NOT "${name_case}" STREQUAL "" AND NOT "${name_case}" STREQUAL "canonical")
        message(FATAL_ERROR "ShimmyPortableArchive: NAME_CASE must be canonical or lower, not '${name_case}'")
    endif()
    set(${out_var} "${product}-${version}-${tail}" PARENT_SCOPE)
endfunction()

# Builds the archive now. Used by the script entry and by the custom command.
function(shimmy_portable_archive_build)
    foreach(var PRODUCT VERSION PLATFORM BINARY LICENSE OUTPUT_DIR)
        if(NOT ${var})
            message(FATAL_ERROR "ShimmyPortableArchive: ${var} is required")
        endif()
    endforeach()
    foreach(var BINARY LICENSE README)
        if(${var} AND NOT EXISTS "${${var}}")
            message(FATAL_ERROR "ShimmyPortableArchive: ${var} file not found: ${${var}}")
        endif()
    endforeach()
    if(NOT VERSION MATCHES "^[0-9]")
        message(FATAL_ERROR "ShimmyPortableArchive: VERSION must start with a digit, not '${VERSION}'")
    endif()
    _shimmy_portable_normalize_arch(arch_norm "${ARCH}")
    shimmy_portable_archive_name(archive_name "${PRODUCT}" "${VERSION}" "${PLATFORM}" "${NAME_CASE}" "${arch_norm}")
    string(TOLOWER "${PLATFORM}" platform_l)
    if(platform_l STREQUAL "windows")
        if(NOT PE_CHECK)
            message(FATAL_ERROR "ShimmyPortableArchive: PE_CHECK is required for a Windows archive")
            return()
        endif()
        execute_process(COMMAND "${PE_CHECK}" release "${BINARY}" unsigned RESULT_VARIABLE gate)
        if(NOT gate EQUAL 0)
            message(FATAL_ERROR "ShimmyPortableArchive: ${BINARY} fails the release gate (${gate})")
            return()
        endif()
    endif()
    if(TITLE)
        set(title "${TITLE}")
    else()
        set(title "${PRODUCT}")
    endif()

    # Named after the archive, so two platforms of one product can pack at the same time.
    set(stage "${OUTPUT_DIR}/.portable-stage-${archive_name}")
    file(REMOVE_RECURSE "${stage}")
    file(MAKE_DIRECTORY "${stage}")
    get_filename_component(binary_name "${BINARY}" NAME)
    file(COPY "${BINARY}" DESTINATION "${stage}")
    file(COPY "${LICENSE}" DESTINATION "${stage}")
    get_filename_component(license_name "${LICENSE}" NAME)
    if(NOT license_name STREQUAL "LICENSE")
        file(RENAME "${stage}/${license_name}" "${stage}/LICENSE")
    endif()
    file(WRITE "${stage}/portable.txt" "${SHIMMY_PORTABLE_MARKER_TEXT}")
    if(README)
        configure_file("${README}" "${stage}/README.txt" COPYONLY)
    else()
        file(WRITE "${stage}/README.txt"
"${title} ${VERSION} Portable

Run ${binary_name}. portable.txt sits beside it, so the game keeps everything in this folder.
Saves and settings stay in the user folder. Delete portable.txt to use the per-user folders instead.
Keep your saves when you update: unpack the new archive over this folder.
")
    endif()

    set(archive "${OUTPUT_DIR}/${archive_name}")
    file(REMOVE "${archive}")
    if(platform_l STREQUAL "windows")
        set(format zip)
        set(flags cf)
    else()
        set(format gnutar)
        set(flags czf)
    endif()
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -E tar ${flags} "${archive}" --format=${format} "--mtime=2020-01-01 00:00:00 UTC"
                "${binary_name}" portable.txt README.txt LICENSE
        WORKING_DIRECTORY "${stage}"
        RESULT_VARIABLE rc
        ERROR_VARIABLE err
    )
    file(REMOVE_RECURSE "${stage}")
    if(NOT rc EQUAL 0)
        message(FATAL_ERROR "ShimmyPortableArchive: packing ${archive_name} failed: ${err}")
    endif()
    message(STATUS "Packed ${archive}")
endfunction()

function(shimmy_add_portable_archive)
    cmake_parse_arguments(PA "" "TARGET;PRODUCT;VERSION;PLATFORM;BINARY;LICENSE;OUTPUT_DIR;README;TITLE;ARCH;NAME_CASE" "DEPENDS" ${ARGN})
    foreach(var TARGET PRODUCT VERSION PLATFORM BINARY LICENSE OUTPUT_DIR)
        if(NOT PA_${var})
            message(FATAL_ERROR "shimmy_add_portable_archive requires ${var}")
        endif()
    endforeach()
    if(PA_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "shimmy_add_portable_archive: unknown arguments ${PA_UNPARSED_ARGUMENTS}")
    endif()
    shimmy_portable_archive_name(archive_name "${PA_PRODUCT}" "${PA_VERSION}" "${PA_PLATFORM}" "${PA_NAME_CASE}" "${PA_ARCH}")
    set(output "${PA_OUTPUT_DIR}/${archive_name}")
    if(TARGET ${PA_BINARY})
        set(binary_arg "$<TARGET_FILE:${PA_BINARY}>")
        set(binary_dep ${PA_BINARY})
    else()
        set(binary_arg "${PA_BINARY}")
        set(binary_dep "${PA_BINARY}")
    endif()
    set(script_args
        "-DPRODUCT=${PA_PRODUCT}" "-DVERSION=${PA_VERSION}" "-DPLATFORM=${PA_PLATFORM}"
        "-DBINARY=${binary_arg}" "-DLICENSE=${PA_LICENSE}" "-DOUTPUT_DIR=${PA_OUTPUT_DIR}")
    set(file_deps "${PA_LICENSE}")
    string(TOLOWER "${PA_PLATFORM}" platform_l)
    if(platform_l STREQUAL "windows")
        shimmy_pe_release_tool(checker)
        list(APPEND script_args "-DPE_CHECK=${checker}")
    endif()
    if(PA_README)
        list(APPEND script_args "-DREADME=${PA_README}")
        list(APPEND file_deps "${PA_README}")
    endif()
    if(PA_TITLE)
        list(APPEND script_args "-DTITLE=${PA_TITLE}")
    endif()
    if(PA_ARCH)
        list(APPEND script_args "-DARCH=${PA_ARCH}")
    endif()
    if(PA_NAME_CASE)
        list(APPEND script_args "-DNAME_CASE=${PA_NAME_CASE}")
    endif()
    add_custom_command(
        OUTPUT "${output}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${PA_OUTPUT_DIR}"
        COMMAND "${CMAKE_COMMAND}" ${script_args} -P "${CMAKE_CURRENT_FUNCTION_LIST_FILE}"
        DEPENDS ${binary_dep} ${file_deps} ${PA_DEPENDS} "${CMAKE_CURRENT_FUNCTION_LIST_FILE}"
        COMMENT "Packing Portable archive: ${archive_name}"
        VERBATIM
    )
    add_custom_target(${PA_TARGET} ALL DEPENDS "${output}")
    set(${PA_TARGET}_OUTPUT "${output}" PARENT_SCOPE)
endfunction()

if(CMAKE_SCRIPT_MODE_FILE AND CMAKE_SCRIPT_MODE_FILE STREQUAL CMAKE_CURRENT_LIST_FILE)
    shimmy_portable_archive_build()
endif()
