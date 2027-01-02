# SPDX-License-Identifier: MIT
# A cross built Windows program goes through the release path of a port: stripped with a symbol sidecar,
# manifest and icon, setup and msi packages and a Portable archive. SHIMMY_FIXTURE_CASE=dirty packages a program
# that keeps its symbols, which the release gate must refuse.
cmake_minimum_required(VERSION 3.25)
project(WindowsRelease C)
set(CMAKE_C_STANDARD 23)

include("${SHIMMY_SOURCE_DIR}/cmake/ShimmyLean.cmake")
include("${SHIMMY_SOURCE_DIR}/cmake/ShimmyDesktopBundle.cmake")
include("${SHIMMY_SOURCE_DIR}/cmake/ShimmyPortableArchive.cmake")

add_executable(game main.c)
shimmy_add_win32_manifest_and_icon(TARGET game TITLE Game VERSION 1.2.3 ICON_ICO app.ico)
set(out "${CMAKE_BINARY_DIR}/release")
set(names PRODUCT Game VERSION 1.2.3 ARCH x86_64)
if(SHIMMY_FIXTURE_CASE STREQUAL "dirty")
    shimmy_add_windows_package(TARGET release_all DRIVER setup SIGNING unsigned ${names} PROGRAM game
        OUTPUT_DIR "${out}")
    return()
endif()

shimmy_strip_on_link(game)
shimmy_add_windows_package(TARGET package_setup DRIVER setup SIGNING unsigned ${names} PROGRAM game
    OUTPUT_DIR "${out}")
shimmy_add_portable_archive(TARGET portable PRODUCT Game VERSION 1.2.3 PLATFORM windows BINARY game
    LICENSE "${SHIMMY_SOURCE_DIR}/LICENSE" OUTPUT_DIR "${out}")
# The build fails when the sidecar of the symbols is missing.
add_custom_target(release_all
    COMMAND "${CMAKE_COMMAND}" -E md5sum "$<TARGET_FILE:game>.debug"
    VERBATIM)
add_dependencies(release_all package_setup portable)
find_program(WIXL wixl)
if(WIXL)
    shimmy_add_windows_package(TARGET package_msi DRIVER msi SIGNING unsigned ${names} PROGRAM game
        OUTPUT_DIR "${out}"
        OPTIONS SHIMMY_PACKAGE_OPTION_MANUFACTURER=Maker
            SHIMMY_PACKAGE_OPTION_UPGRADE_CODE=0f8fad5b-d9cb-469f-a165-70867728950e)
    add_dependencies(release_all package_msi)
endif()
