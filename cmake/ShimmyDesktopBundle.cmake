# SPDX-License-Identifier: MIT
# Declarative desktop packaging for Shimmy port repositories. Pure CMake: no Python, no shell.
#
#   shimmy_add_win32_manifest_and_icon(TARGET <tgt> TITLE <title> VERSION <ver> [ICON_ICO <path>])
#       Generates the canonical Win32 manifest (asInvoker, ComCtl32 v6, PerMonitorV2 DPI, Windows 10
#       and 11 support, long paths, UTF-8 code page) and a resource script holding that manifest,
#       the optional .ico and a VERSIONINFO block, in the build tree, and compiles it into <tgt>.
#       A port keeps no .rc or .manifest file. Does nothing when the target platform is not Windows.
#
#   shimmy_check_win32_manifest(TARGET <tgt> VERSION <ver> [LEVEL asInvoker|requireAdministrator] [ICON])
#       Checks the linked program after every link: one manifest with the number 1 that asks for LEVEL
#       (asInvoker by default) and names VERSION, and with ICON an icon group with the number 1. The build fails
#       when one is missing. Runs on the build machine, so a cross build needs no Windows. Does nothing when the
#       target platform is not Windows.
#
#   SHIMMY_LINUX_DEB_RECOMMENDS
#       The Debian Recommends line for a Linux port package: the X11 and Wayland client libraries,
#       xkbcommon, PipeWire, PulseAudio or ALSA, D-Bus and the desktop portal that SDL3 and Shimmy
#       open at run time. A cache entry, so a port reads it right after FetchContent_MakeAvailable(shimmy), for
#       example set(CPACK_DEBIAN_PACKAGE_RECOMMENDS "${SHIMMY_LINUX_DEB_RECOMMENDS}").

include_guard(GLOBAL)
include(CMakeParseArguments)
include("${CMAKE_CURRENT_LIST_DIR}/ShimmyHostTool.cmake")

set(SHIMMY_LINUX_DEB_RECOMMENDS
    "libx11-6, libwayland-client0, libwayland-cursor0, libwayland-egl1, libxkbcommon0, libpipewire-0.3-0t64 | libpipewire-0.3-0, libpulse0 | libasound2t64, libdbus-1-3, xdg-desktop-portal"
    CACHE STRING "Debian Recommends for a Linux port package of Shimmy and SDL3" FORCE)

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
    if(SW_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "shimmy_add_win32_manifest_and_icon: unknown arguments ${SW_UNPARSED_ARGUMENTS}")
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

function(shimmy_check_win32_manifest)
    cmake_parse_arguments(PARSE_ARGV 0 SW "ICON" "TARGET;VERSION;LEVEL" "")
    if(NOT SW_TARGET OR NOT SW_VERSION OR SW_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "shimmy_check_win32_manifest takes TARGET, VERSION, LEVEL and ICON, got: ${ARGN}")
    endif()
    if(NOT WIN32)
        return()
    endif()
    if(NOT SW_LEVEL)
        set(SW_LEVEL asInvoker)
    endif()
    set(icon "")
    if(SW_ICON)
        set(icon icon)
    endif()
    _shimmy_numeric_version("${SW_VERSION}" numeric)
    string(REPLACE "," "." dotted "${numeric}")
    set(tools "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../tools")
    shimmy_host_tool(checker NAME shimmy_pe_check
        SOURCES "${tools}/shimmy_pe_check_main.c" "${tools}/shimmy_pe_check.c" DEPENDS "${tools}/shimmy_pe_check.h")
    add_custom_command(TARGET ${SW_TARGET} POST_BUILD
        COMMAND "${checker}" "$<TARGET_FILE:${SW_TARGET}>" ${SW_LEVEL} ${dotted} ${icon}
        COMMENT "Checking the manifest of ${SW_TARGET}"
        VERBATIM)
endfunction()
