# SPDX-License-Identifier: MIT
# The `msi` packaging driver of cmake/ShimmyWindowsPackage.cmake: a per machine Windows Installer package built
# with wixl of msitools on the build machine. It installs the program into Program Files\<product> with a Start
# menu shortcut. It writes no save, setting or crash report, so an uninstall or update never touches them.
#
#   cmake -DINPUT=<program.exe> -DOUTPUT=<package.msi> -DPRODUCT=<p> -DVERSION=<v> -DARCH=x86_64|x86
#         -DMANUFACTURER=<name> -DUPGRADE_CODE=<guid> -P ShimmyPackageMsi.cmake
#
# A port passes OPTIONS SHIMMY_PACKAGE_OPTION_MANUFACTURER=... and SHIMMY_PACKAGE_OPTION_UPGRADE_CODE=....
# UPGRADE_CODE is a GUID that stays the same for every release of one product, so a new version replaces the old.
cmake_minimum_required(VERSION 3.25)

# Escapes a text for an XML attribute.
function(_shimmy_msi_xml text out)
    string(REPLACE "&" "&amp;" text "${text}")
    string(REPLACE "<" "&lt;" text "${text}")
    string(REPLACE "\"" "&quot;" text "${text}")
    set(${out} "${text}" PARENT_SCOPE)
endfunction()

function(shimmy_package_msi)
    foreach(var INPUT OUTPUT PRODUCT VERSION ARCH MANUFACTURER UPGRADE_CODE)
        if(NOT ${var})
            message(FATAL_ERROR "ShimmyPackageMsi: ${var} is required")
            return()
        endif()
    endforeach()
    set(hex "[0-9A-Fa-f]")
    set(four "${hex}${hex}${hex}${hex}")
    if(NOT UPGRADE_CODE MATCHES "^${four}${four}-${four}-${four}-${four}-${four}${four}${four}$")
        message(FATAL_ERROR "ShimmyPackageMsi: UPGRADE_CODE is a GUID, not '${UPGRADE_CODE}'")
        return()
    endif()
    if(NOT VERSION MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+")
        message(FATAL_ERROR "ShimmyPackageMsi: VERSION starts with three numbers, not '${VERSION}'")
        return()
    endif()
    string(REGEX MATCH "^[0-9]+\\.[0-9]+\\.[0-9]+" numeric "${VERSION}")
    if(ARCH STREQUAL "x86_64")
        set(wix_arch x64)
        set(folder ProgramFiles64Folder)
        set(win64 yes)
    elseif(ARCH STREQUAL "x86")
        set(wix_arch x86)
        set(folder ProgramFilesFolder)
        set(win64 no)
    else()
        message(FATAL_ERROR "ShimmyPackageMsi: ARCH is x86_64 or x86, not '${ARCH}'")
        return()
    endif()
    find_program(SHIMMY_WIXL wixl)
    if(NOT SHIMMY_WIXL)
        message(FATAL_ERROR "ShimmyPackageMsi: no wixl was found. Fix: install the wixl package.")
        return()
    endif()
    _shimmy_msi_xml("${PRODUCT}" product)
    _shimmy_msi_xml("${MANUFACTURER}" manufacturer)
    _shimmy_msi_xml("${INPUT}" source)
    get_filename_component(file_name "${INPUT}" NAME)
    _shimmy_msi_xml("${file_name}" file_name)
    set(wxs "${OUTPUT}.wxs")
    file(WRITE "${wxs}"
"<?xml version=\"1.0\" encoding=\"utf-8\"?>
<Wix xmlns=\"http://schemas.microsoft.com/wix/2006/wi\">
  <Product Id=\"*\" Name=\"${product}\" Language=\"1033\" Version=\"${numeric}\" Manufacturer=\"${manufacturer}\"
           UpgradeCode=\"${UPGRADE_CODE}\">
    <Package InstallerVersion=\"200\" Compressed=\"yes\" InstallScope=\"perMachine\"/>
    <MajorUpgrade DowngradeErrorMessage=\"A newer version of ${product} is already installed.\"/>
    <Media Id=\"1\" Cabinet=\"package.cab\" EmbedCab=\"yes\"/>
    <Directory Id=\"TARGETDIR\" Name=\"SourceDir\">
      <Directory Id=\"${folder}\">
        <Directory Id=\"INSTALLDIR\" Name=\"${product}\">
          <Component Id=\"Program\" Guid=\"*\" Win64=\"${win64}\">
            <File Id=\"ProgramFile\" Source=\"${source}\" Name=\"${file_name}\" KeyPath=\"yes\">
              <Shortcut Id=\"StartMenu\" Directory=\"ProgramMenuFolder\" Name=\"${product}\"
                        WorkingDirectory=\"INSTALLDIR\" Advertise=\"yes\"/>
            </File>
          </Component>
        </Directory>
      </Directory>
      <Directory Id=\"ProgramMenuFolder\"/>
    </Directory>
    <Feature Id=\"Main\" Level=\"1\">
      <ComponentRef Id=\"Program\"/>
    </Feature>
  </Product>
</Wix>
")
    execute_process(COMMAND "${SHIMMY_WIXL}" --arch ${wix_arch} -o "${OUTPUT}" "${wxs}"
        RESULT_VARIABLE status ERROR_VARIABLE said)
    if(NOT status EQUAL 0)
        message(FATAL_ERROR "ShimmyPackageMsi: wixl failed (${status}): ${said}")
        return()
    endif()
    file(REMOVE "${wxs}")
endfunction()

if(CMAKE_SCRIPT_MODE_FILE AND CMAKE_SCRIPT_MODE_FILE STREQUAL CMAKE_CURRENT_LIST_FILE)
    shimmy_package_msi()
endif()
