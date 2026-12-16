# SPDX-License-Identifier: MIT
# Declarative desktop packaging for Shimmy port repositories. Pure CMake: no Python, no shell.
#
#   shimmy_add_win32_manifest_and_icon(TARGET <tgt> TITLE <title> VERSION <ver> [ICON_ICO <path>])
#       Generates the canonical Win32 manifest (asInvoker, ComCtl32 v6, PerMonitorV2 DPI, Windows 10
#       and 11 support, long paths, UTF-8 code page) and a resource script holding that manifest,
#       the optional .ico and a VERSIONINFO block, in the build tree, and compiles it into <tgt>.
#       A port keeps no .rc or .manifest file. Does nothing when the target platform is not Windows.
#
#   shimmy_add_portable_archive(TARGET <tgt> OUTPUT <path> FORMAT <zip|tar.gz> FILES <file|target>...
#                               [ROOT_DIR <name>])
#       Packs a portable archive whose one top folder (ROOT_DIR, default the OUTPUT name without its
#       extension) holds every FILES entry and the portable.txt marker that selects Portable mode.
#       A FILES entry that names a target packs that target's binary.

include_guard(GLOBAL)
include(CMakeParseArguments)

# Answers "a,b,c,d" from the leading numbers of a version such as 1.2.3-unstable.1.
function(_shimmy_numeric_version version out_var)
    string(REGEX MATCHALL "[0-9]+" parts "${version}")
    list(LENGTH parts n)
    while(n LESS 4)
        list(APPEND parts 0)
        list(LENGTH parts n)
    endwhile()
    list(SUBLIST parts 0 4 parts)
    string(JOIN "," joined ${parts})
    set(${out_var} "${joined}" PARENT_SCOPE)
endfunction()

# Escapes a string for a quoted resource script literal.
function(_shimmy_rc_quote text out_var)
    string(REPLACE "\"" "\"\"" text "${text}")
    set(${out_var} "${text}" PARENT_SCOPE)
endfunction()

function(shimmy_add_win32_manifest_and_icon)
    cmake_parse_arguments(SW "" "TARGET;TITLE;VERSION;ICON_ICO" "" ${ARGN})
    if(NOT SW_TARGET OR NOT SW_TITLE OR NOT SW_VERSION)
        message(FATAL_ERROR "shimmy_add_win32_manifest_and_icon: TARGET, TITLE and VERSION are required.")
    endif()
    if(NOT TARGET ${SW_TARGET})
        message(FATAL_ERROR "shimmy_add_win32_manifest_and_icon: ${SW_TARGET} is not a target. Fix: call it after add_executable.")
    endif()
    if(NOT WIN32)
        return()
    endif()
    if(SW_ICON_ICO)
        get_filename_component(SW_ICON_ICO "${SW_ICON_ICO}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
        if(NOT EXISTS "${SW_ICON_ICO}")
            message(FATAL_ERROR "shimmy_add_win32_manifest_and_icon: ICON_ICO ${SW_ICON_ICO} does not exist.")
        endif()
    endif()

    enable_language(RC)
    set(dir "${CMAKE_CURRENT_BINARY_DIR}/shimmy-win32/${SW_TARGET}")
    _shimmy_numeric_version("${SW_VERSION}" numeric)
    string(REPLACE "," "." dotted "${numeric}")
    string(MAKE_C_IDENTIFIER "${SW_TARGET}" ident)

    file(WRITE "${dir}/${SW_TARGET}.manifest.tmp"
"<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>
<assembly xmlns=\"urn:schemas-microsoft-com:asm.v1\" manifestVersion=\"1.0\">
  <assemblyIdentity type=\"win32\" name=\"Shimmy.${ident}\" version=\"${dotted}\" processorArchitecture=\"*\"/>
  <trustInfo xmlns=\"urn:schemas-microsoft-com:asm.v3\">
    <security>
      <requestedPrivileges>
        <requestedExecutionLevel level=\"asInvoker\" uiAccess=\"false\"/>
      </requestedPrivileges>
    </security>
  </trustInfo>
  <dependency>
    <dependentAssembly>
      <assemblyIdentity type=\"win32\" name=\"Microsoft.Windows.Common-Controls\" version=\"6.0.0.0\"
                        processorArchitecture=\"*\" publicKeyToken=\"6595b64144ccf1df\" language=\"*\"/>
    </dependentAssembly>
  </dependency>
  <compatibility xmlns=\"urn:schemas-microsoft-com:compatibility.v1\">
    <application>
      <supportedOS Id=\"{8e0f7a12-bfb3-4fe8-b9a5-48fd50a15a9a}\"/>
    </application>
  </compatibility>
  <application xmlns=\"urn:schemas-microsoft-com:asm.v3\">
    <windowsSettings>
      <dpiAware xmlns=\"http://schemas.microsoft.com/SMI/2005/WindowsSettings\">true/pm</dpiAware>
      <dpiAwareness xmlns=\"http://schemas.microsoft.com/SMI/2016/WindowsSettings\">PerMonitorV2</dpiAwareness>
      <longPathAware xmlns=\"http://schemas.microsoft.com/SMI/2016/WindowsSettings\">true</longPathAware>
      <activeCodePage xmlns=\"http://schemas.microsoft.com/SMI/2019/WindowsSettings\">UTF-8</activeCodePage>
    </windowsSettings>
  </application>
</assembly>
")
    configure_file("${dir}/${SW_TARGET}.manifest.tmp" "${dir}/${SW_TARGET}.manifest" COPYONLY)

    _shimmy_rc_quote("${SW_TITLE}" title)
    _shimmy_rc_quote("${SW_VERSION}" version)
    # Numeric resource types keep the script free of Windows SDK headers: 24 is RT_MANIFEST and
    # 1 is CREATEPROCESS_MANIFEST_RESOURCE_ID, 0x40004 is VOS_NT_WINDOWS32 and 1 is VFT_APP.
    set(rc "1 24 \"${dir}/${SW_TARGET}.manifest\"\n")
    if(SW_ICON_ICO)
        string(APPEND rc "1 ICON \"${SW_ICON_ICO}\"\n")
    endif()
    string(APPEND rc
"1 VERSIONINFO
FILEVERSION ${numeric}
PRODUCTVERSION ${numeric}
FILEFLAGSMASK 0x3F
FILEFLAGS 0x0
FILEOS 0x40004
FILETYPE 0x1
FILESUBTYPE 0x0
BEGIN
  BLOCK \"StringFileInfo\"
  BEGIN
    BLOCK \"040904B0\"
    BEGIN
      VALUE \"FileDescription\", \"${title}\"
      VALUE \"FileVersion\", \"${version}\"
      VALUE \"InternalName\", \"${SW_TARGET}\"
      VALUE \"ProductName\", \"${title}\"
      VALUE \"ProductVersion\", \"${version}\"
    END
  END
  BLOCK \"VarFileInfo\"
  BEGIN
    VALUE \"Translation\", 0x409, 1200
  END
END
")
    file(WRITE "${dir}/${SW_TARGET}.rc.tmp" "${rc}")
    configure_file("${dir}/${SW_TARGET}.rc.tmp" "${dir}/${SW_TARGET}.rc" COPYONLY)

    target_sources(${SW_TARGET} PRIVATE "${dir}/${SW_TARGET}.rc")
    set_property(SOURCE "${dir}/${SW_TARGET}.rc" APPEND PROPERTY OBJECT_DEPENDS
                 "${dir}/${SW_TARGET}.manifest" ${SW_ICON_ICO})
    if(MSVC)
        # The resource carries the manifest, so the linker must not embed a second one.
        target_link_options(${SW_TARGET} PRIVATE /MANIFEST:NO)
    endif()
endfunction()

function(shimmy_add_portable_archive)
    cmake_parse_arguments(SP "" "TARGET;OUTPUT;FORMAT;ROOT_DIR" "FILES" ${ARGN})
    if(NOT SP_TARGET OR NOT SP_OUTPUT OR NOT SP_FORMAT OR NOT SP_FILES)
        message(FATAL_ERROR "shimmy_add_portable_archive: TARGET, OUTPUT, FORMAT and FILES are required.")
    endif()
    get_filename_component(output "${SP_OUTPUT}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_BINARY_DIR}")
    get_filename_component(output_name "${output}" NAME)

    if(SP_FORMAT STREQUAL "zip")
        set(tar_args cf "${output}" --format=zip)
        string(REGEX REPLACE "\\.zip$" "" default_root "${output_name}")
    elseif(SP_FORMAT STREQUAL "tar.gz")
        set(tar_args czf "${output}")
        string(REGEX REPLACE "\\.tar\\.gz$|\\.tgz$" "" default_root "${output_name}")
    else()
        message(FATAL_ERROR "shimmy_add_portable_archive: FORMAT ${SP_FORMAT} is not zip or tar.gz.")
    endif()
    set(root "${default_root}")
    if(SP_ROOT_DIR)
        set(root "${SP_ROOT_DIR}")
    endif()

    # The stage folder is the archive command's working folder, so it exists from configure on and
    # only its root folder is rebuilt per pack.
    set(stage "${CMAKE_CURRENT_BINARY_DIR}/shimmy-portable/${SP_TARGET}")
    file(MAKE_DIRECTORY "${stage}")
    set(marker "${CMAKE_CURRENT_BINARY_DIR}/shimmy-portable/${SP_TARGET}.portable.txt")
    # The text matches shimmy_paths_write_portable_marker.
    file(WRITE "${marker}.tmp"
"This file selects Portable mode.
Every save, setting and crash report stays in the user folder beside the game.
Delete this file to use the Standard per-user folders instead.
")
    configure_file("${marker}.tmp" "${marker}" COPYONLY)

    set(copy_cmds)
    set(deps "${marker}")
    foreach(f IN LISTS SP_FILES)
        if(TARGET ${f})
            list(APPEND copy_cmds COMMAND ${CMAKE_COMMAND} -E copy "$<TARGET_FILE:${f}>" "${stage}/${root}/")
            list(APPEND deps ${f})
        else()
            get_filename_component(abs "${f}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
            if(IS_DIRECTORY "${abs}")
                get_filename_component(dir_name "${abs}" NAME)
                list(APPEND copy_cmds COMMAND ${CMAKE_COMMAND} -E copy_directory "${abs}" "${stage}/${root}/${dir_name}")
            else()
                list(APPEND copy_cmds COMMAND ${CMAKE_COMMAND} -E copy "${abs}" "${stage}/${root}/")
            endif()
            list(APPEND deps "${abs}")
        endif()
    endforeach()

    add_custom_command(
        OUTPUT "${output}"
        COMMAND ${CMAKE_COMMAND} -E remove_directory "${stage}/${root}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${stage}/${root}"
        ${copy_cmds}
        COMMAND ${CMAKE_COMMAND} -E copy "${marker}" "${stage}/${root}/portable.txt"
        COMMAND ${CMAKE_COMMAND} -E remove -f "${output}"
        COMMAND ${CMAKE_COMMAND} -E tar ${tar_args} "${root}"
        WORKING_DIRECTORY "${stage}"
        DEPENDS ${deps}
        COMMENT "Packing Shimmy portable archive: ${output}"
        VERBATIM
    )
    add_custom_target(${SP_TARGET} ALL DEPENDS "${output}")
endfunction()
