# SPDX-License-Identifier: MIT
cmake_minimum_required(VERSION 3.25)
project(Shimmy VERSION 0.1.0 LANGUAGES C)
set(SHIMMY_VERSION_STRING "${PROJECT_VERSION}-unstable.1")

set(CMAKE_C_STANDARD 23)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

# Every function and data item gets its own section and the linker drops what nothing calls, so a
# game that links the Shimmy archive carries only the parts it runs.
include(cmake/ShimmyLean.cmake)
shimmy_lean_global()

# Every target of this project takes the MoTech lint profile: its warnings, safety checks and bounds
# traps, in host and player builds. The Windows and browser builds keep the plain warning set.
if(NOT WIN32 AND NOT EMSCRIPTEN)
    include(cmake/ShimmyMoTech.cmake)
endif()
# Release programs link through ThinLTO with a bounded cache. Fetched libraries stay out of it.
include(cmake/ShimmyLinker.cmake)
shimmy_linker_global()
function(shimmy_warnings target)
    target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/src")
    if(BUILD_TESTING)
        target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/tests")
    endif()
    if(UNIX)
        target_compile_definitions(${target} PRIVATE _GNU_SOURCE)
    endif()
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /D_CRT_SECURE_NO_WARNINGS)
    elseif(WIN32 OR EMSCRIPTEN)
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -Werror)
    else()
        motech_lint_profile(TARGET ${target} TIER 0)
    endif()
endfunction()

option(SHIMMY_BUILD_RUNTIME "Build shared SDL3 game services" OFF)
if(EMSCRIPTEN)
    # A browser has no desktop windows to draw: the installer, uninstaller and crash dialogs
    # are native GUI targets. The runtime and the web bundle are what runs there.
    set(SHIMMY_BUILD_RUNTIME ON)
    set(SHIMMY_BUILD_GUI OFF CACHE BOOL "Build the native desktop GUI" FORCE)
    set(SHIMMY_BUILD_ANDROID_TESTS OFF CACHE BOOL "Build Android JVM tests" FORCE)
endif()
if(SHIMMY_BUILD_RUNTIME)
    # The runtime fills MoTech host contracts, so it takes the pinned MoTech on every platform.
    include(cmake/ShimmyMoTech.cmake)
    if(EMSCRIPTEN)
        # SDL3 comes from the Emscripten port, not find_package.
        add_library(shimmy_sdl3_port INTERFACE)
        target_compile_options(shimmy_sdl3_port INTERFACE --use-port=sdl3 -pthread)
        target_link_options(shimmy_sdl3_port INTERFACE --use-port=sdl3 -pthread)
        add_library(SDL3::SDL3 ALIAS shimmy_sdl3_port)
    elseif(NOT TARGET SDL3::SDL3 AND NOT TARGET SDL3::SDL3-static)
        find_package(SDL3 REQUIRED)
    endif()
    add_library(shimmy_runtime STATIC
        runtime/src/video.c runtime/src/audio.c
        runtime/src/clock.c runtime/src/files.c runtime/src/url.c
        runtime/src/cpu_budget.c runtime/src/host/host_env.c)
    # A NativeActivity game opens a link through JNI, see include/shimmy/runtime/url.h. Every game
    # Activity takes an orientation request the same way, see include/shimmy/runtime/orientation.h.
    if(ANDROID)
        target_sources(shimmy_runtime PRIVATE runtime/src/url_android.c runtime/src/orientation_android.c)
    endif()
    if(UNIX)
        target_link_libraries(shimmy_runtime PUBLIC m)
    endif()
    target_link_libraries(shimmy_runtime PUBLIC motech_contracts)
    target_include_directories(shimmy_runtime PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>)
    if(WIN32)
        target_compile_definitions(shimmy_runtime PRIVATE _WIN32_WINNT=0x0A00 WINVER=0x0A00)
    endif()
    if(TARGET SDL3::SDL3)
        target_link_libraries(shimmy_runtime PUBLIC SDL3::SDL3)
    else()
        target_link_libraries(shimmy_runtime PUBLIC SDL3::SDL3-static)
    endif()
    target_compile_features(shimmy_runtime PUBLIC c_std_23)
    shimmy_warnings(shimmy_runtime)
endif()

if(NOT EMSCRIPTEN)
    option(SHIMMY_BUILD_GUI "Build the native desktop GUI (Wayland first on Linux, Win32 on Windows)" ON)
    option(SHIMMY_BUILD_ANDROID_TESTS "Build and run pure-JVM Android helper unit tests when javac/java are found" ON)
endif()

include(cmake/ShimmyWebBundle.cmake)
if(EMSCRIPTEN)
    # Only the runtime and the web bundle exist in a browser. Everything below is a desktop or
    # Android target.
    add_executable(shimmy_smoke_web samples/web_boot/boot_check.c)
    target_link_libraries(shimmy_smoke_web PRIVATE shimmy_runtime motech_viewport)
    shimmy_warnings(shimmy_smoke_web)
    shimmy_add_web_bundle(TARGET shimmy_smoke_web TITLE "Shimmy smoke" INBOX_ACCEPT ".bin")
    # emrun prints what the page prints and ends with its exit code.
    target_link_options(shimmy_smoke_web PRIVATE --emrun -sEXIT_RUNTIME=1)

    include(CTest)
    if(BUILD_TESTING)
        # The host module on a real page with a stand-in game. The browser runs it, through emrun.
        shimmy_web_host_target()
        add_executable(test_web_host integration/test_web_host.c web/js.c)
        target_include_directories(test_web_host PRIVATE web)
        shimmy_warnings(test_web_host)
        set_target_properties(test_web_host PROPERTIES
            SUFFIX ".html" RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/web/test_web_host")
        target_link_options(test_web_host PRIVATE --emrun -sEXIT_RUNTIME=1 -sENVIRONMENT=web -sALLOW_MEMORY_GROWTH=1
            "-sEXPORTED_FUNCTIONS=['_main','_malloc']")
        add_dependencies(test_web_host shimmy_web_host)
        add_custom_command(TARGET test_web_host POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:shimmy_web_host>"
                "$<TARGET_FILE_DIR:test_web_host>/shimmy-host.mjs"
            VERBATIM)
        # The rules of the host that need no page, in the node of the Emscripten SDK.
        add_executable(test_shimmy_web_host_rules tests/test_shimmy_web_host_rules.c web/host_rules.c)
        target_include_directories(test_shimmy_web_host_rules PRIVATE web)
        shimmy_warnings(test_shimmy_web_host_rules)
        add_test(NAME test_shimmy_web_host_rules COMMAND test_shimmy_web_host_rules)
    endif()
    return()
endif()

set(SHIMMY_SOURCES
    src/shimmy_version.c
    src/shimmy_release.c
    src/shimmy_desktop.c
    src/shimmy_wizard.c
    src/shimmy_wizard_install.c
    src/shimmy_manifest.c
    src/shimmy_png.c
    src/shimmy_fs.c
    src/shimmy_fs_system.c
    src/shimmy_paths.c
    src/host/shimmy_host_env.c
    src/shimmy_crash.c
    src/shimmy_crash_record.c
    src/shimmy_crash_ui.c
    src/shimmy_uninstall.c
    src/shimmy_uninstall_ui.c
    src/shimmy_dialog.c
    src/shimmy_inflate.c
    src/shimmy_payload.c
    src/shimmy_payload_pack.c
)
if(WIN32)
    list(APPEND SHIMMY_SOURCES src/shimmy_crash_win32.c)
else()
    list(APPEND SHIMMY_SOURCES src/shimmy_crash_posix.c src/shimmy_posix.c)
endif()

set(SHIMMY_WIN32_GUI OFF)
set(SHIMMY_LINUX_GUI OFF)
if(SHIMMY_BUILD_GUI AND WIN32)
    set(SHIMMY_WIN32_GUI ON)
elseif(SHIMMY_BUILD_GUI AND UNIX AND NOT APPLE)
    set(SHIMMY_LINUX_GUI ON)
endif()

if(SHIMMY_WIN32_GUI)
    list(APPEND SHIMMY_SOURCES src/shimmy_win32.c src/shimmy_win32_dialog.c
        src/shimmy_win32_window.c src/shimmy_win32_badge.c)
elseif(SHIMMY_LINUX_GUI)
    # Native Wayland runs first. X11 loads libX11.so.6 with dlopen only when Wayland fails, so the
    # Xlib headers are needed to build and no X11 library is linked. FreeType draws the text.
    find_package(Threads REQUIRED)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(SHIMMY_WL wayland-client wayland-cursor xkbcommon)
    pkg_get_variable(SHIMMY_WL_PROTOCOLS_DIR wayland-protocols pkgdatadir)
    pkg_check_modules(SHIMMY_FT freetype2 fontconfig)
    pkg_check_modules(SHIMMY_X11 x11)
    pkg_check_modules(SHIMMY_DBUS dbus-1)
    find_program(SHIMMY_WAYLAND_SCANNER wayland-scanner)
    if(NOT SHIMMY_WL_FOUND OR NOT SHIMMY_WL_PROTOCOLS_DIR OR NOT SHIMMY_WAYLAND_SCANNER OR NOT SHIMMY_FT_FOUND
       OR NOT SHIMMY_X11_FOUND OR NOT SHIMMY_DBUS_FOUND)
        message(FATAL_ERROR
            "Shimmy Linux GUI needs wayland-client, wayland-cursor, xkbcommon, wayland-protocols, wayland-scanner, "
            "freetype2, fontconfig, and the x11 and dbus-1 headers. "
            "Fix: install pkgconf libwayland-dev libwayland-bin wayland-protocols libxkbcommon-dev libfreetype-dev "
            "libfontconfig-dev libx11-dev libdbus-1-dev, or pass -DSHIMMY_BUILD_GUI=OFF.")
    endif()

    set(SHIMMY_WL_GEN_DIR "${CMAKE_CURRENT_BINARY_DIR}/wayland-protocols")
    file(MAKE_DIRECTORY "${SHIMMY_WL_GEN_DIR}")
    set(SHIMMY_WL_PROTOCOLS
        "stable/xdg-shell/xdg-shell.xml"
        "unstable/xdg-decoration/xdg-decoration-unstable-v1.xml"
        "unstable/xdg-foreign/xdg-foreign-unstable-v2.xml"
    )
    foreach(proto IN LISTS SHIMMY_WL_PROTOCOLS)
        get_filename_component(proto_name "${proto}" NAME_WE)
        set(proto_xml "${SHIMMY_WL_PROTOCOLS_DIR}/${proto}")
        set(proto_header "${SHIMMY_WL_GEN_DIR}/${proto_name}-client-protocol.h")
        set(proto_code "${SHIMMY_WL_GEN_DIR}/${proto_name}-protocol.c")
        add_custom_command(
            OUTPUT "${proto_header}" "${proto_code}"
            COMMAND "${SHIMMY_WAYLAND_SCANNER}" client-header "${proto_xml}" "${proto_header}"
            COMMAND "${SHIMMY_WAYLAND_SCANNER}" private-code "${proto_xml}" "${proto_code}"
            DEPENDS "${proto_xml}"
            COMMENT "Generating Wayland protocol ${proto_name}"
            VERBATIM
        )
        list(APPEND SHIMMY_SOURCES "${proto_code}")
        list(APPEND SHIMMY_WL_GENERATED_HEADERS "${proto_header}")
    endforeach()

    list(APPEND SHIMMY_SOURCES
        src/shimmy_render.c
        src/shimmy_dialog_render.c
        src/shimmy_linux_session.c
        src/shimmy_linux_select.c
        src/shimmy_linux_dialog.c
        src/shimmy_backend_wayland.c
        src/shimmy_backend_x11.c
        src/shimmy_portal.c
        ${SHIMMY_WL_GENERATED_HEADERS}
    )
else()
    list(APPEND SHIMMY_SOURCES src/shimmy_dialog_none.c)
endif()

# The Ko-fi support badge, rasterized once from its SVG, ships inside the library as PNG bytes.
set(SHIMMY_BADGE_PNG "${CMAKE_CURRENT_SOURCE_DIR}/assets/kofi-badge.png")
set(SHIMMY_BADGE_C "${CMAKE_CURRENT_BINARY_DIR}/generated/shimmy_support_badge_png.c")
add_custom_command(
    OUTPUT "${SHIMMY_BADGE_C}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/generated"
    COMMAND ${CMAKE_COMMAND} "-DIN=${SHIMMY_BADGE_PNG}" "-DOUT=${SHIMMY_BADGE_C}"
        -DSYMBOL=shimmy_support_badge_png_bytes -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/ShimmyEmbedFile.cmake"
    DEPENDS "${SHIMMY_BADGE_PNG}" "${CMAKE_CURRENT_SOURCE_DIR}/cmake/ShimmyEmbedFile.cmake"
    COMMENT "Embedding the support badge PNG"
    VERBATIM
)
list(APPEND SHIMMY_SOURCES "${SHIMMY_BADGE_C}")

add_library(shimmy STATIC ${SHIMMY_SOURCES})
target_include_directories(shimmy PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)
target_compile_definitions(shimmy PRIVATE SHIMMY_LIBRARY_VERSION="${SHIMMY_VERSION_STRING}")
if(SHIMMY_WIN32_GUI OR SHIMMY_LINUX_GUI)
    target_compile_definitions(shimmy PRIVATE SHIMMY_HAS_GUI=1)
endif()

shimmy_warnings(shimmy)
shimmy_thin_lto(shimmy)

if(WIN32)
    # Windows 10 APIs: process handle lists for the crash helper and thread stack guarantees.
    target_compile_definitions(shimmy PRIVATE _WIN32_WINNT=0x0A00 WINVER=0x0A00)
    target_link_libraries(shimmy PUBLIC
        comctl32
        shell32
        ole32
        uuid
        gdi32
        user32
    )
elseif(SHIMMY_LINUX_GUI)
    # libX11 and libdbus-1 are opened with dlopen, so only their headers join the build.
    # wayland-scanner writes these headers, so they are not held to the warnings of our own code.
    target_include_directories(shimmy SYSTEM PRIVATE "${SHIMMY_WL_GEN_DIR}")
    target_include_directories(shimmy PRIVATE
        ${SHIMMY_WL_INCLUDE_DIRS}
        ${SHIMMY_FT_INCLUDE_DIRS}
        ${SHIMMY_X11_INCLUDE_DIRS}
        ${SHIMMY_DBUS_INCLUDE_DIRS}
    )
    target_link_libraries(shimmy PUBLIC
        ${SHIMMY_WL_LINK_LIBRARIES}
        ${SHIMMY_FT_LINK_LIBRARIES}
        Threads::Threads
        ${CMAKE_DL_LIBS}
    )
endif()

# The Android file picker of a game APK, see include/shimmy/pick_file.h. An Android game links it
# alone. Elsewhere it holds only the rules the unit test checks.
add_library(shimmy_pick_file STATIC src/shimmy_pick_file.c)
if(ANDROID)
    target_sources(shimmy_pick_file PRIVATE src/shimmy_pick_file_android.c)
endif()
target_include_directories(shimmy_pick_file PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)
shimmy_warnings(shimmy_pick_file)

# Win32 manifest and resources for every port that adds Shimmy.
include(cmake/ShimmyDesktopBundle.cmake)
# The keyboard enter guard and the D3D12 descriptor heap fix for ports that build SDL3 from source.
include(cmake/ShimmySDL3Wayland.cmake)
include(cmake/ShimmySdl3D3d12.cmake)
# Helpers a port calls for its own build: host tools, source names and kept configure answers.
include(cmake/ShimmyHostTool.cmake)
include(cmake/ShimmySourceMaps.cmake)
include(cmake/ShimmyConfigureAnswers.cmake)

# The release standard check is a build tool, so no game links it.
add_library(shimmy_standard STATIC src/shimmy_standard.c src/shimmy_standard_text.c src/shimmy_standard_ui.c)
target_link_libraries(shimmy_standard PUBLIC shimmy)
shimmy_warnings(shimmy_standard)
shimmy_thin_lto(shimmy_standard)

add_executable(shimmy_release tools/shimmy_release.c)
target_link_libraries(shimmy_release PRIVATE shimmy_standard)
shimmy_warnings(shimmy_release)
shimmy_thin_lto(shimmy_release)

# The payload packer runs on the build machine. A cross build compiles it with the host compiler
# instead (cmake/ShimmyPayload.cmake), so the target does not get one.
set(SHIMMY_PAYLOAD_SOURCES src/shimmy_payload.c src/shimmy_payload_pack.c src/shimmy_inflate.c)
if(NOT CMAKE_CROSSCOMPILING)
    add_executable(shimmy_payload tools/shimmy_payload_main.c tools/shimmy_payload.c ${SHIMMY_PAYLOAD_SOURCES})
    target_include_directories(shimmy_payload PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
    shimmy_warnings(shimmy_payload)
    shimmy_thin_lto(shimmy_payload)
endif()
include(cmake/ShimmyPayload.cmake)

if(UNIX AND NOT APPLE AND NOT CMAKE_CROSSCOMPILING)
    add_executable(shimmy_pack_run tools/shimmy_pack_run_main.c tools/shimmy_pack_run.c ${SHIMMY_PAYLOAD_SOURCES})
    target_include_directories(shimmy_pack_run PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
    shimmy_warnings(shimmy_pack_run)
    shimmy_thin_lto(shimmy_pack_run)
    include(cmake/ShimmyRunBundle.cmake)
endif()

# shimmy_add_portable_archive packs the canonical Windows zip or Linux tar.gz Portable archive.
include(cmake/ShimmyPortableArchive.cmake)

include(CTest)
if(BUILD_TESTING)
    # The MoTech guard reads the source tree and fails on any finding above tools/guard_clean.baseline.
    # It runs on the build machine, so a cross build and a build inside a game leave it out.
    if(PROJECT_IS_TOP_LEVEL AND NOT WIN32 AND NOT CMAKE_CROSSCOMPILING)
        add_custom_target(shimmy_guard ALL DEPENDS motech_guard)
        motech_enable_guardrails(CONFIG ${PROJECT_SOURCE_DIR}/tools/motech_guard.cfg)
    endif()

    # A unit test touches no disk, process or display, so a tenth of a second is plenty. A sanitizer
    # makes a program many times slower, so there the limit of the test preset applies.
    function(shimmy_unit_test test_name)
        set_tests_properties(${test_name} PROPERTIES LABELS unit)
        if(NOT CMAKE_C_FLAGS MATCHES "-fsanitize=")
            set_tests_properties(${test_name} PROPERTIES TIMEOUT 0.1)
        endif()
    endfunction()

    # The files of the unit tests live in memory. The tests also reach the internal helpers.
    add_library(shimmy_memfs STATIC tests/memfs.c)
    target_include_directories(shimmy_memfs PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/tests")
    target_link_libraries(shimmy_memfs PUBLIC shimmy)
    shimmy_warnings(shimmy_memfs)

    function(shimmy_add_c_test test_name source_file)
        add_executable(${test_name} ${source_file})
        target_link_libraries(${test_name} PRIVATE shimmy_memfs)
        shimmy_warnings(${test_name})
        # A Release program of the suite is stripped as a release ships it, and matches its Debug build.
        shimmy_strip_on_link(${test_name})
        set_property(GLOBAL APPEND PROPERTY SHIMMY_CORE_SUITE ${test_name})
        add_test(NAME ${test_name} COMMAND ${test_name})
        shimmy_unit_test(${test_name})
    endfunction()

    # An integration test runs the library on the real system: files, processes, displays and tools.
    # Each one writes only under its own scratch folder in the build tree.
    set(SHIMMY_TEST_SCRATCH "${CMAKE_CURRENT_BINARY_DIR}/test-scratch")
    function(shimmy_add_integration_test test_name source_file)
        add_executable(${test_name} ${source_file})
        target_link_libraries(${test_name} PRIVATE shimmy_memfs)
        shimmy_warnings(${test_name})
        add_test(NAME ${test_name} COMMAND ${test_name} ${ARGN})
        set_tests_properties(${test_name} PROPERTIES LABELS integration)
    endfunction()

    shimmy_add_c_test(test_shimmy_fs tests/test_shimmy_fs.c)
    shimmy_add_integration_test(integration_files integration/test_files.c "${SHIMMY_TEST_SCRATCH}/files")
    if(UNIX)
        # The game start and the crash capture on a fake ShimmyPosix table.
        shimmy_add_c_test(test_shimmy_launch tests/test_shimmy_launch.c)
        add_executable(test_shimmy_crash_posix tests/test_shimmy_crash_posix.c)
        target_link_libraries(test_shimmy_crash_posix PRIVATE shimmy_memfs)
        shimmy_warnings(test_shimmy_crash_posix)
        # A process captures one crash, so each case is a run of its own.
        foreach(shimmy_case install fault null-call abort trap ignored helper-start modules helper-bundles)
            add_test(NAME test_shimmy_crash_posix_${shimmy_case} COMMAND test_shimmy_crash_posix ${shimmy_case})
            shimmy_unit_test(test_shimmy_crash_posix_${shimmy_case})
        endforeach()
        # The two packer command lines on files in memory.
        shimmy_add_c_test(test_shimmy_run_bundle tests/test_shimmy_run_bundle.c)
        target_sources(test_shimmy_run_bundle PRIVATE tools/shimmy_pack_run.c)
        target_include_directories(test_shimmy_run_bundle PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/tools")
    endif()
    shimmy_add_c_test(test_shimmy_payload_cli tests/test_shimmy_payload_cli.c)
    target_sources(test_shimmy_payload_cli PRIVATE tools/shimmy_payload.c)
    target_include_directories(test_shimmy_payload_cli PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/tools")
    if(PROJECT_IS_TOP_LEVEL)
        # The packaging scripts with stand-ins for every program and file. They run with the build.
        add_custom_target(shimmy_cmake_unit_tests ALL
            COMMAND ${CMAKE_COMMAND} -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/cmake/portable_archive_test.cmake"
            COMMAND ${CMAKE_COMMAND} -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/cmake/android_apk_test.cmake"
            COMMAND ${CMAKE_COMMAND} -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/cmake/link_checks_test.cmake"
            COMMAND ${CMAKE_COMMAND} -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/cmake/build_needs_test.cmake"
            COMMAND ${CMAKE_COMMAND} -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/cmake/toolchains_test.cmake"
            COMMAND ${CMAKE_COMMAND} -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/cmake/windows_release_test.cmake"
            COMMAND ${CMAKE_COMMAND} -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/cmake/virus_scan_test.cmake"
            VERBATIM)
    endif()
    # The fixture projects of the build helpers and of every toolchain file this machine can link for.
    if(PROJECT_IS_TOP_LEVEL AND UNIX AND NOT CMAKE_CROSSCOMPILING)
        include(tests/cmake/project_tests.cmake)
    endif()
    shimmy_add_c_test(test_shimmy_pe_check tests/test_shimmy_pe_check.c)
    target_sources(test_shimmy_pe_check PRIVATE tools/shimmy_pe_check.c)
    target_include_directories(test_shimmy_pe_check PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/tools")
    shimmy_add_c_test(test_shimmy_version tests/test_shimmy_version.c)
    # The rules of the browser host that need no page are plain C, so every build tests them.
    shimmy_add_c_test(test_shimmy_web_host_rules tests/test_shimmy_web_host_rules.c)
    target_sources(test_shimmy_web_host_rules PRIVATE web/host_rules.c)
    target_include_directories(test_shimmy_web_host_rules PRIVATE web)
    shimmy_add_c_test(test_shimmy_pick_file tests/test_shimmy_pick_file.c)
    target_link_libraries(test_shimmy_pick_file PRIVATE shimmy_pick_file)
    # A C++ game reads the public headers inside extern "C" and calls the picker. The Android
    # declarations link against a C fake, so a name without C linkage fails the build. A cross build and a build inside a game leave it
    # out, so neither needs a C++ compiler.
    if(PROJECT_IS_TOP_LEVEL AND NOT CMAKE_CROSSCOMPILING)
        enable_language(CXX)
        add_executable(test_shimmy_pick_file_cpp
            tests/pick_file_cpp/test_pick_file.cpp tests/pick_file_cpp/fake_pick_file.c)
        target_include_directories(test_shimmy_pick_file_cpp PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/pick_file_cpp")
        target_compile_definitions(test_shimmy_pick_file_cpp PRIVATE __ANDROID__=1)
        # runtime/files.h reads the MoTech file system contract.
        include(cmake/ShimmyMoTech.cmake)
        target_link_libraries(test_shimmy_pick_file_cpp PRIVATE shimmy_pick_file motech_contracts)
        # The test uses no C++ library. The C driver links it with the flags of the sanitize preset.
        set_target_properties(test_shimmy_pick_file_cpp PROPERTIES LINKER_LANGUAGE C)
        shimmy_warnings(test_shimmy_pick_file_cpp)
        add_test(NAME test_shimmy_pick_file_cpp COMMAND test_shimmy_pick_file_cpp)
        shimmy_unit_test(test_shimmy_pick_file_cpp)
    endif()
    shimmy_add_c_test(test_shimmy_release tests/test_shimmy_release.c)
    shimmy_add_c_test(test_shimmy_standard tests/test_shimmy_standard.c)
    target_link_libraries(test_shimmy_standard PRIVATE shimmy_standard)
    # The release helper prints canonical names and globs, and refuses a desktop name with no moniker.
    add_test(NAME shimmy_release_name COMMAND shimmy_release name Game 1.2.3 linux portable tar.gz)
    set_tests_properties(shimmy_release_name PROPERTIES PASS_REGULAR_EXPRESSION "^Game-1.2.3-Linux-x86_64-Portable.tar.gz")
    add_test(NAME shimmy_release_glob COMMAND shimmy_release glob windows portable zip)
    set_tests_properties(shimmy_release_glob PROPERTIES PASS_REGULAR_EXPRESSION "^[*]-Windows-x86_64-Portable.zip")
    add_test(NAME shimmy_release_check COMMAND shimmy_release check Game-1.2.3-Windows-x64-Installer.exe SHA256SUMS
                                              Game-1.2.3-Android-universal.apk)
    add_test(NAME shimmy_release_check_refuses COMMAND shimmy_release check Game-1.2.3-Windows-x86_64.exe)
    set_tests_properties(shimmy_release_check_refuses PROPERTIES WILL_FAIL TRUE)
    # Both receipts verify and print the same scan table. A good receipt prints it, a refused receipt does not.
    file(SHA256 "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE" shimmy_license_sha256)
    set(shimmy_smoke_dir "${CMAKE_CURRENT_BINARY_DIR}/release-smoke")
    set(shimmy_smoke_badge https://img.shields.io/badge/Clean-brightgreen)
    set(shimmy_smoke_table
        "^\\| File \\| Result \\| SHA-256 \\|\n\\| --- \\| --- \\| --- \\|\n\\| `LICENSE` \\| !\\[Clean\\]\\(${shimmy_smoke_badge}\\) \\| `${shimmy_license_sha256}` \\|\n$")
    set(shimmy_smoke_attest "Provider: GitHub Artifact Attestations\n${shimmy_license_sha256}  LICENSE  ")
    set(shimmy_smoke_yarax "Scanner: YARA-X\n${shimmy_license_sha256}  LICENSE  ")
    file(WRITE "${shimmy_smoke_dir}/attest-good.txt" "${shimmy_smoke_attest}verified\nAttestation: smoke\n")
    file(WRITE "${shimmy_smoke_dir}/attest-failed.txt" "${shimmy_smoke_attest}failed\nAttestation: smoke\n")
    file(WRITE "${shimmy_smoke_dir}/attest-nobundle.txt" "${shimmy_smoke_attest}verified\n")
    file(WRITE "${shimmy_smoke_dir}/yarax-good.txt" "${shimmy_smoke_yarax}clean\nMatches: 0\nErrors: 0\n")
    file(WRITE "${shimmy_smoke_dir}/yarax-match.txt" "${shimmy_smoke_yarax}match\nMatches: 1\nErrors: 0\n")
    file(WRITE "${shimmy_smoke_dir}/yarax-error.txt" "${shimmy_smoke_yarax}clean\nMatches: 0\nErrors: 1\n")
    foreach(shimmy_smoke attest-good:attestation yarax-good:yarax)
        string(REPLACE ":" ";" shimmy_smoke_parts "${shimmy_smoke}")
        list(GET shimmy_smoke_parts 0 shimmy_smoke_name)
        list(GET shimmy_smoke_parts 1 shimmy_smoke_kind)
        add_test(NAME shimmy_release_table_${shimmy_smoke_kind} COMMAND shimmy_release table ${shimmy_smoke_kind}
                 "${shimmy_smoke_dir}/${shimmy_smoke_name}.txt" ${shimmy_smoke_badge}
                 "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE")
        set_tests_properties(shimmy_release_table_${shimmy_smoke_kind} PROPERTIES
            PASS_REGULAR_EXPRESSION "${shimmy_smoke_table}")
        add_test(NAME shimmy_release_verify_${shimmy_smoke_kind} COMMAND shimmy_release verify ${shimmy_smoke_kind}
                 "${shimmy_smoke_dir}/${shimmy_smoke_name}.txt" "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE")
    endforeach()
    foreach(shimmy_smoke attest-failed:attestation attest-nobundle:attestation yarax-match:yarax yarax-error:yarax
                         attest-good:yarax yarax-good:attestation attest-good:other)
        string(REPLACE ":" ";" shimmy_smoke_parts "${shimmy_smoke}")
        list(GET shimmy_smoke_parts 0 shimmy_smoke_name)
        list(GET shimmy_smoke_parts 1 shimmy_smoke_kind)
        add_test(NAME shimmy_release_refuses_${shimmy_smoke_name}_as_${shimmy_smoke_kind}
                 COMMAND shimmy_release table ${shimmy_smoke_kind} "${shimmy_smoke_dir}/${shimmy_smoke_name}.txt"
                 ${shimmy_smoke_badge} "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE")
        set_tests_properties(shimmy_release_refuses_${shimmy_smoke_name}_as_${shimmy_smoke_kind} PROPERTIES
            WILL_FAIL TRUE)
    endforeach()
    shimmy_add_c_test(test_shimmy_desktop tests/test_shimmy_desktop.c)
    shimmy_add_c_test(test_shimmy_exec_quote tests/test_shimmy_exec_quote.c)
    shimmy_add_c_test(test_shimmy_wizard tests/test_shimmy_wizard.c)
    shimmy_add_c_test(test_shimmy_png tests/test_shimmy_png.c)
    shimmy_add_c_test(test_shimmy_payload tests/test_shimmy_payload.c)
    # The same checks on a megabyte and ten times the damaged streams take longer than a unit test may.
    add_test(NAME integration_payload_soak COMMAND test_shimmy_payload 1048576 3000)
    set_tests_properties(integration_payload_soak PROPERTIES LABELS integration)
    # A port shaped consumer project checks SHIMMY_LINUX_DEB_RECOMMENDS in its scope and
    # shimmy_patch_sdl3_wayland on a stand in SDL3 target, then runs the patched lookup.
    if(NOT CMAKE_CROSSCOMPILING AND NOT CMAKE_VERSION VERSION_LESS 3.18)
        set(SHIMMY_SDL3_WAYLAND_FIXTURE_ARGS
            --build-generator "${CMAKE_GENERATOR}"
            --build-makeprogram "${CMAKE_MAKE_PROGRAM}"
            --build-options "-DSHIMMY_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}"
                "-DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}")
        # The fixture reads the MoTech this build already fetched, so the test needs no network.
        if(shimmy_motech_dir)
            list(APPEND SHIMMY_SDL3_WAYLAND_FIXTURE_ARGS "-DFETCHCONTENT_SOURCE_DIR_MOTECH=${shimmy_motech_dir}")
        endif()
        add_test(NAME test_shimmy_sdl3_wayland
            COMMAND ${CMAKE_CTEST_COMMAND} --build-and-test
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/sdl3_wayland" "${SHIMMY_TEST_SCRATCH}/sdl3-wayland"
                --build-target test_sdl3_wayland ${SHIMMY_SDL3_WAYLAND_FIXTURE_ARGS}
                --test-command test_sdl3_wayland)
        set_tests_properties(test_shimmy_sdl3_wayland PROPERTIES PASS_REGULAR_EXPRESSION "5 cases passed")
        add_test(NAME test_shimmy_sdl3_wayland_drift
            COMMAND ${CMAKE_CTEST_COMMAND} --build-and-test
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/sdl3_wayland" "${SHIMMY_TEST_SCRATCH}/sdl3-wayland-drift"
                ${SHIMMY_SDL3_WAYLAND_FIXTURE_ARGS} -DSHIMMY_FIXTURE_DRIFT=ON)
        set_tests_properties(test_shimmy_sdl3_wayland_drift PROPERTIES
            PASS_REGULAR_EXPRESSION "Wayland[ \n]+scancode[ \n]+lookup[ \n]+changed")
    endif()
    if(UNIX AND CMAKE_NM)
        # The core archive names no SDL symbol. The build fails when it does.
        add_custom_target(shimmy_check_no_sdl ALL
            COMMAND ${CMAKE_COMMAND} -DNM=${CMAKE_NM} -DARCHIVE=$<TARGET_FILE:shimmy>
                -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/ShimmyCheckNoSDL.cmake"
            VERBATIM)
        add_dependencies(shimmy_check_no_sdl shimmy)
    endif()
    # The devices and the persistent folder of the runtime on an SDL in the test file and a file system in
    # memory. The MoTech headers come from motech_contracts.
    # They take the headers of SDL3 and link no SDL.
    if(UNIX AND NOT CMAKE_CROSSCOMPILING)
        include(cmake/ShimmyMoTech.cmake)
        find_path(SHIMMY_SDL3_HEADERS SDL3/SDL_audio.h)
        if(SHIMMY_SDL3_HEADERS)
            add_executable(test_shimmy_runtime_devices tests/test_shimmy_runtime_devices.c
                runtime/src/video.c runtime/src/audio.c runtime/src/clock.c)
            # The browser build of the audio output, compiled natively.
            add_executable(test_shimmy_audio_unlock tests/test_shimmy_audio_unlock.c runtime/src/audio.c)
            target_compile_definitions(test_shimmy_audio_unlock PRIVATE __EMSCRIPTEN__=1)
            target_include_directories(test_shimmy_audio_unlock PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/tests/browser_stubs")
            add_executable(test_shimmy_runtime_files tests/test_shimmy_runtime_files.c runtime/src/files.c)
            # The link opener, and its browser build compiled natively.
            add_executable(test_shimmy_runtime_url tests/test_shimmy_runtime_url.c runtime/src/url.c)
            add_executable(test_shimmy_runtime_url_web tests/test_shimmy_runtime_url.c runtime/src/url.c)
            target_compile_definitions(test_shimmy_runtime_url_web PRIVATE __EMSCRIPTEN__=1)
            target_include_directories(test_shimmy_runtime_url_web PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/tests/browser_stubs")
            target_include_directories(test_shimmy_runtime_url PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/runtime/src")
            target_include_directories(test_shimmy_runtime_url_web PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/runtime/src")
            foreach(shimmy_device_test test_shimmy_runtime_devices test_shimmy_audio_unlock test_shimmy_runtime_files
                    test_shimmy_runtime_url test_shimmy_runtime_url_web)
                target_include_directories(${shimmy_device_test} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
                target_include_directories(${shimmy_device_test} SYSTEM PRIVATE "${SHIMMY_SDL3_HEADERS}")
                shimmy_warnings(${shimmy_device_test})
                target_link_libraries(${shimmy_device_test} PRIVATE motech_contracts m)
                add_test(NAME ${shimmy_device_test} COMMAND ${shimmy_device_test})
                shimmy_unit_test(${shimmy_device_test})
            endforeach()
            # The NativeActivity link opener against a Java VM in the test file, on the jni.h of a JDK.
            find_package(JNI QUIET)
            if(JAVA_INCLUDE_PATH AND JAVA_INCLUDE_PATH2)
                add_executable(test_shimmy_runtime_url_android tests/test_shimmy_runtime_url_android.c
                    runtime/src/url.c runtime/src/url_android.c)
                target_compile_definitions(test_shimmy_runtime_url_android PRIVATE __ANDROID__=1)
                target_include_directories(test_shimmy_runtime_url_android PRIVATE
                    "${CMAKE_CURRENT_SOURCE_DIR}/include" "${CMAKE_CURRENT_SOURCE_DIR}/runtime/src")
                target_include_directories(test_shimmy_runtime_url_android SYSTEM PRIVATE
                    "${SHIMMY_SDL3_HEADERS}" "${JAVA_INCLUDE_PATH}" "${JAVA_INCLUDE_PATH2}")
                shimmy_warnings(test_shimmy_runtime_url_android)
                target_link_libraries(test_shimmy_runtime_url_android PRIVATE motech_contracts m)
                add_test(NAME test_shimmy_runtime_url_android COMMAND test_shimmy_runtime_url_android)
                shimmy_unit_test(test_shimmy_runtime_url_android)
                add_executable(test_shimmy_runtime_orientation_android
                    tests/test_shimmy_runtime_orientation_android.c runtime/src/orientation_android.c)
                target_compile_definitions(test_shimmy_runtime_orientation_android PRIVATE __ANDROID__=1)
                target_include_directories(test_shimmy_runtime_orientation_android PRIVATE
                    "${CMAKE_CURRENT_SOURCE_DIR}/include")
                target_include_directories(test_shimmy_runtime_orientation_android SYSTEM PRIVATE
                    "${SHIMMY_SDL3_HEADERS}" "${JAVA_INCLUDE_PATH}" "${JAVA_INCLUDE_PATH2}")
                shimmy_warnings(test_shimmy_runtime_orientation_android)
                add_test(NAME test_shimmy_runtime_orientation_android
                    COMMAND test_shimmy_runtime_orientation_android)
                shimmy_unit_test(test_shimmy_runtime_orientation_android)
            else()
                message(STATUS "No jni.h, so the Android link opener test does not run")
            endif()
        else()
            message(STATUS "No SDL3 headers, so the runtime device and file tests do not run")
        endif()
    endif()
    # The CPU budget needs no SDL, so its tests compile the source directly without the runtime.
    add_executable(test_shimmy_runtime_cpu tests/test_shimmy_runtime_cpu.c)
    add_executable(integration_cpu_probe integration/test_cpu_probe.c)
    foreach(shimmy_cpu_test test_shimmy_runtime_cpu integration_cpu_probe)
        if(SHIMMY_BUILD_RUNTIME)
            target_link_libraries(${shimmy_cpu_test} PRIVATE shimmy_runtime)
        else()
            target_sources(${shimmy_cpu_test} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/runtime/src/cpu_budget.c"
                "${CMAKE_CURRENT_SOURCE_DIR}/runtime/src/host/host_env.c")
            target_include_directories(${shimmy_cpu_test} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
            if(WIN32)
                target_compile_definitions(${shimmy_cpu_test} PRIVATE _WIN32_WINNT=0x0A00 WINVER=0x0A00)
            endif()
        endif()
        shimmy_warnings(${shimmy_cpu_test})
        add_test(NAME ${shimmy_cpu_test} COMMAND ${shimmy_cpu_test})
    endforeach()
    shimmy_unit_test(test_shimmy_runtime_cpu)
    set_tests_properties(integration_cpu_probe PROPERTIES LABELS integration)
    shimmy_add_c_test(test_shimmy_paths tests/test_shimmy_paths.c)
    if(UNIX)
        # The manifest test writes its paths with '/'.
        shimmy_add_c_test(test_shimmy_manifest tests/test_shimmy_manifest.c)
    endif()
    shimmy_add_c_test(test_shimmy_crash tests/test_shimmy_crash.c)
    shimmy_add_c_test(test_shimmy_uninstall tests/test_shimmy_uninstall.c)
    shimmy_add_c_test(test_shimmy_dialog tests/test_shimmy_dialog.c)
    if(SHIMMY_LINUX_GUI)
        # The Linux renderer, dialogs and wizard sessions draw in the fonts of the system.
        shimmy_add_integration_test(integration_render integration/test_render.c)
        shimmy_add_integration_test(integration_dialog tests/test_shimmy_dialog.c)
        target_compile_definitions(integration_dialog PRIVATE SHIMMY_TEST_LINUX_GUI=1)
        shimmy_add_integration_test(integration_linux_session integration/test_linux_session.c)
        shimmy_add_integration_test(integration_display integration/test_display.c "${SHIMMY_TEST_SCRATCH}/display")

        # The core binaries must run on a system with zero X11 libraries installed.
        set(SHIMMY_NO_X11_BINARIES $<TARGET_FILE:integration_linux_session>)
        add_custom_target(shimmy_check_no_x11 ALL
            COMMAND ${CMAKE_COMMAND}
                "-DBINARIES=${SHIMMY_NO_X11_BINARIES}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/ShimmyCheckNoX11.cmake"
            VERBATIM)
        add_dependencies(shimmy_check_no_x11 integration_linux_session)
    endif()

    if(SHIMMY_BUILD_ANDROID_TESTS AND NOT CMAKE_CROSSCOMPILING)
        find_program(SHIMMY_JAVAC javac)
        find_program(SHIMMY_JAVA java)
        if(SHIMMY_JAVAC AND SHIMMY_JAVA)
            set(SHIMMY_ANDROID_CLASSES_DIR "${CMAKE_CURRENT_BINARY_DIR}/android_jvm_classes")
            set(SHIMMY_ANDROID_JAVA_DIR "${CMAKE_CURRENT_SOURCE_DIR}/android/java/io/shimmy/installer")
            set(SHIMMY_ANDROID_JVM_SOURCES)
            # The pure Java helpers. android/tests/stubs/jvm stands in for the four android.content
            # types the config reader touches.
            foreach(name ShimmyGameConfig ShimmyCrashReport ShimmyCrashStore ShimmyPickCopy ShimmyLaunchArguments)
                list(APPEND SHIMMY_ANDROID_JVM_SOURCES "${SHIMMY_ANDROID_JAVA_DIR}/${name}.java")
            endforeach()
            file(GLOB_RECURSE SHIMMY_ANDROID_JVM_STUBS "${CMAKE_CURRENT_SOURCE_DIR}/android/tests/stubs/jvm/*.java")
            list(APPEND SHIMMY_ANDROID_JVM_SOURCES ${SHIMMY_ANDROID_JVM_STUBS}
                "${CMAKE_CURRENT_SOURCE_DIR}/android/tools/ShimmyApkPack.java"
                "${CMAKE_CURRENT_SOURCE_DIR}/android/tests/ShimmyAndroidTests.java"
            )
            add_custom_command(
                OUTPUT "${SHIMMY_ANDROID_CLASSES_DIR}/ShimmyAndroidTests.class"
                COMMAND ${CMAKE_COMMAND} -E make_directory "${SHIMMY_ANDROID_CLASSES_DIR}"
                COMMAND "${SHIMMY_JAVAC}" --release 11 -Xlint:all -Xlint:-serial -Werror
                    -d "${SHIMMY_ANDROID_CLASSES_DIR}" ${SHIMMY_ANDROID_JVM_SOURCES}
                DEPENDS ${SHIMMY_ANDROID_JVM_SOURCES}
                COMMENT "Compiling Shimmy Android pure-JVM helper tests"
                VERBATIM
            )
            add_custom_target(shimmy_android_jvm_tests ALL
                DEPENDS "${SHIMMY_ANDROID_CLASSES_DIR}/ShimmyAndroidTests.class"
            )

            add_test(
                NAME test_shimmy_android_jvm
                COMMAND "${SHIMMY_JAVA}"
                    "-Dshimmy.source.dir=${CMAKE_CURRENT_SOURCE_DIR}"
                    -cp "${SHIMMY_ANDROID_CLASSES_DIR}" ShimmyAndroidTests
            )

        else()
            message(STATUS "No javac and java, so the Android tests do not run")
        endif()
    endif()

    # The deterministic core suite is every unit test of the library that takes no argument. It stands last, after
    # every test joined the suite. The target shimmy_core_parity builds the suite as Debug and stripped Release and
    # compares the two. ci/build and the Linux job of GitHub build it after the tests.
    if(UNIX AND NOT CMAKE_CROSSCOMPILING)
        get_property(shimmy_core_suite GLOBAL PROPERTY SHIMMY_CORE_SUITE)
        list(JOIN shimmy_core_suite "\n" shimmy_core_names)
        file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/core-suite.txt" "${shimmy_core_names}\n")
        add_custom_target(shimmy_core_suite DEPENDS ${shimmy_core_suite})
        if(PROJECT_IS_TOP_LEVEL AND NOT CMAKE_C_FLAGS MATCHES "-fsanitize=")
            add_custom_target(shimmy_core_parity
                COMMAND "${CMAKE_COMMAND}" "-DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}"
                    "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/parity"
                    "-DOPTIONS=-DCMAKE_C_COMPILER=${CMAKE_C_COMPILER};-DFETCHCONTENT_SOURCE_DIR_MOTECH=${shimmy_motech_dir}"
                    -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/parity/run_parity.cmake"
                USES_TERMINAL
                VERBATIM)
        endif()
    endif()
endif()
