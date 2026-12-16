# SPDX-License-Identifier: MIT
cmake_minimum_required(VERSION 3.16)
project(Shimmy VERSION 0.1.0 LANGUAGES C)
set(SHIMMY_VERSION_STRING "${PROJECT_VERSION}-unstable.1")

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

option(SHIMMY_BUILD_GUI "Build native desktop 2-pane GUI (Wayland on Linux, Win32 on Windows)" ON)
option(SHIMMY_LINUX_X11_PLUGIN "Build the optional shimmy_backend_x11.so plugin loaded when Wayland is unavailable" ON)
option(SHIMMY_ENABLE_FREETYPE "Use FreeType and Fontconfig for anti-aliased text when available" ON)
option(SHIMMY_BUILD_EXAMPLES "Build minimal example consumer targets" ON)
option(SHIMMY_BUILD_ANDROID_TESTS "Build and run pure-JVM Android helper unit tests when javac/java are found" ON)

set(SHIMMY_SOURCES
    src/shimmy_version.c
    src/shimmy_desktop.c
    src/shimmy_wizard.c
    src/shimmy_render.c
    src/shimmy_png.c
    src/shimmy_fs.c
    src/shimmy_paths.c
    src/shimmy_crash.c
    src/shimmy_crash_record.c
    src/shimmy_crash_ui.c
    src/shimmy_uninstall.c
    src/shimmy_uninstall_ui.c
    src/shimmy_dialog_render.c
)
if(WIN32)
    list(APPEND SHIMMY_SOURCES src/shimmy_crash_win32.c)
else()
    list(APPEND SHIMMY_SOURCES src/shimmy_crash_posix.c)
endif()

set(SHIMMY_GUI_READY OFF)
if(SHIMMY_BUILD_GUI)
    if(WIN32)
        list(APPEND SHIMMY_SOURCES src/shimmy_win32.c src/shimmy_win32_dialog.c)
        set(SHIMMY_GUI_READY ON)
    elseif(UNIX AND NOT APPLE)
        # Native Wayland is always built in. The core links no X11 library.
        find_package(Threads REQUIRED)
        find_package(PkgConfig)
        if(PkgConfig_FOUND)
            pkg_check_modules(SHIMMY_WL wayland-client wayland-cursor xkbcommon)
            pkg_get_variable(SHIMMY_WL_PROTOCOLS_DIR wayland-protocols pkgdatadir)
        endif()
        find_program(SHIMMY_WAYLAND_SCANNER wayland-scanner)
        if(NOT SHIMMY_WL_FOUND OR NOT SHIMMY_WL_PROTOCOLS_DIR OR NOT SHIMMY_WAYLAND_SCANNER)
            message(FATAL_ERROR
                "Shimmy Linux GUI needs wayland-client, wayland-cursor, xkbcommon, wayland-protocols and wayland-scanner. "
                "Fix: install libwayland-dev wayland-protocols libxkbcommon-dev pkg-config, or pass -DSHIMMY_BUILD_GUI=OFF.")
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
            src/shimmy_linux_session.c
            src/shimmy_linux_select.c
            src/shimmy_backend_wayland.c
            src/shimmy_portal.c
            src/shimmy_linux_dialog.c
            ${SHIMMY_WL_GENERATED_HEADERS}
        )
        set(SHIMMY_GUI_READY ON)

        if(SHIMMY_LINUX_X11_PLUGIN)
            find_package(X11)
            if(NOT X11_FOUND)
                message(FATAL_ERROR
                    "SHIMMY_LINUX_X11_PLUGIN is ON but libX11 headers were not found. "
                    "Fix: install libx11-dev, or pass -DSHIMMY_LINUX_X11_PLUGIN=OFF for a Wayland only build.")
            endif()
        endif()
    endif()
endif()

if(NOT SHIMMY_GUI_READY)
    list(APPEND SHIMMY_SOURCES src/shimmy_dialog_none.c)
endif()

add_library(shimmy STATIC ${SHIMMY_SOURCES})
target_include_directories(shimmy PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)
target_compile_definitions(shimmy PRIVATE SHIMMY_LIBRARY_VERSION="${SHIMMY_VERSION_STRING}")
if(WIN32)
    # Windows 10 APIs: process handle lists for the crash helper and thread stack guarantees.
    target_compile_definitions(shimmy PRIVATE _WIN32_WINNT=0x0A00 WINVER=0x0A00)
endif()

if(NOT MSVC)
    target_compile_options(shimmy PRIVATE -Wall -Wextra -Werror)
else()
    target_compile_options(shimmy PRIVATE /W4 /D_CRT_SECURE_NO_WARNINGS)
endif()

if(WIN32)
    target_link_libraries(shimmy PUBLIC
        comctl32
        comdlg32
        shell32
        ole32
        uuid
        gdi32
        user32
    )
elseif(UNIX AND NOT APPLE)
    if(SHIMMY_GUI_READY)
        target_include_directories(shimmy PRIVATE "${SHIMMY_WL_GEN_DIR}" ${SHIMMY_WL_INCLUDE_DIRS})
        target_link_libraries(shimmy PUBLIC ${SHIMMY_WL_LINK_LIBRARIES} Threads::Threads ${CMAKE_DL_LIBS})
        if(SHIMMY_LINUX_X11_PLUGIN)
            target_compile_definitions(shimmy PRIVATE SHIMMY_LINUX_X11_PLUGIN=1)
        else()
            target_compile_definitions(shimmy PRIVATE SHIMMY_LINUX_X11_PLUGIN=0)
        endif()

        # The portal picker opens libdbus-1 with dlopen. Only its headers are needed to build.
        pkg_check_modules(SHIMMY_DBUS QUIET dbus-1)
        if(SHIMMY_DBUS_FOUND)
            target_compile_definitions(shimmy PRIVATE SHIMMY_HAVE_DBUS_HEADERS=1)
            target_include_directories(shimmy PRIVATE ${SHIMMY_DBUS_INCLUDE_DIRS})
        else()
            message(WARNING "dbus-1 headers not found. The portal file picker is off and the in-app picker is used. "
                            "Fix: install libdbus-1-dev.")
        endif()

        if(SHIMMY_LINUX_X11_PLUGIN)
            add_library(shimmy_backend_x11 MODULE src/shimmy_backend_x11.c)
            set_target_properties(shimmy_backend_x11 PROPERTIES
                PREFIX ""
                C_VISIBILITY_PRESET hidden
            )
            target_include_directories(shimmy_backend_x11 PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
            target_link_libraries(shimmy_backend_x11 PRIVATE X11::X11)
            target_compile_options(shimmy_backend_x11 PRIVATE -Wall -Wextra -Werror)
        endif()
    endif()
    if(SHIMMY_ENABLE_FREETYPE)
        find_package(PkgConfig QUIET)
        if(PkgConfig_FOUND)
            pkg_check_modules(SHIMMY_FT QUIET freetype2 fontconfig)
            if(SHIMMY_FT_FOUND)
                target_compile_definitions(shimmy PRIVATE SHIMMY_HAVE_FREETYPE=1)
                target_include_directories(shimmy PRIVATE ${SHIMMY_FT_INCLUDE_DIRS})
                target_link_libraries(shimmy PUBLIC ${SHIMMY_FT_LINK_LIBRARIES})
            endif()
        endif()
    endif()
endif()

if(UNIX AND NOT APPLE AND NOT CMAKE_CROSSCOMPILING)
    add_executable(shimmy_pack_run tools/shimmy_pack_run.c)
    if(NOT MSVC)
        target_compile_options(shimmy_pack_run PRIVATE -Wall -Wextra -Werror)
    endif()
    include(cmake/ShimmyRunBundle.cmake)
endif()

if(SHIMMY_BUILD_EXAMPLES)
    add_executable(minimal_game examples/minimal_game/minimal_game.c)
    target_link_libraries(minimal_game PRIVATE shimmy)
    if(NOT MSVC)
        target_compile_options(minimal_game PRIVATE -Wall -Wextra -Werror)
    endif()

    if(SHIMMY_GUI_READY)
        add_executable(minimal_installer examples/minimal_game/minimal_installer.c)
        target_link_libraries(minimal_installer PRIVATE shimmy)
        if(NOT MSVC)
            target_compile_options(minimal_installer PRIVATE -Wall -Wextra -Werror)
        endif()
        set(SHIMMY_INSTALLER_PLUGINS)
        if(TARGET shimmy_backend_x11)
            # The plugin is loaded at run time, so it is built beside the installer, never linked.
            add_dependencies(minimal_installer shimmy_backend_x11)
            list(APPEND SHIMMY_INSTALLER_PLUGINS shimmy_backend_x11)
        endif()

        if(TARGET shimmy_pack_run)
            shimmy_add_run_bundle(
                TARGET minimal_game_run_bundle
                OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/minimal-game-1.0.0.run"
                INSTALLER minimal_installer
                GAME_BINARY minimal_game
                GAME_ID "minimal-game"
                VERSION "1.0.0"
                PLUGINS ${SHIMMY_INSTALLER_PLUGINS}
            )
        endif()
    endif()
endif()

include(CTest)
if(BUILD_TESTING)
    function(shimmy_add_c_test test_name source_file)
        add_executable(${test_name} ${source_file})
        target_link_libraries(${test_name} PRIVATE shimmy)
        if(NOT MSVC)
            target_compile_options(${test_name} PRIVATE -Wall -Wextra -Werror)
        else()
            target_compile_options(${test_name} PRIVATE /W4 /D_CRT_SECURE_NO_WARNINGS)
        endif()
        add_test(NAME ${test_name} COMMAND ${test_name} ${ARGN})
    endfunction()

    shimmy_add_c_test(test_shimmy_version tests/test_shimmy_version.c)
    shimmy_add_c_test(test_shimmy_desktop tests/test_shimmy_desktop.c)
    shimmy_add_c_test(test_shimmy_exec_quote tests/test_shimmy_exec_quote.c)
    shimmy_add_c_test(test_shimmy_wizard tests/test_shimmy_wizard.c)
    shimmy_add_c_test(test_shimmy_render tests/test_shimmy_render.c)
    shimmy_add_c_test(test_shimmy_png tests/test_shimmy_png.c)

    # Each engine test writes only under its own scratch folder in the build tree.
    set(SHIMMY_TEST_SCRATCH "${CMAKE_CURRENT_BINARY_DIR}/test-scratch")
    shimmy_add_c_test(test_shimmy_paths tests/test_shimmy_paths.c "${SHIMMY_TEST_SCRATCH}/paths")
    shimmy_add_c_test(test_shimmy_crash tests/test_shimmy_crash.c "${SHIMMY_TEST_SCRATCH}/crash")
    shimmy_add_c_test(test_shimmy_uninstall tests/test_shimmy_uninstall.c "${SHIMMY_TEST_SCRATCH}/uninstall")
    shimmy_add_c_test(test_shimmy_dialog tests/test_shimmy_dialog.c "${SHIMMY_TEST_SCRATCH}/dialog")
    foreach(t test_shimmy_paths test_shimmy_crash test_shimmy_uninstall test_shimmy_dialog)
        target_include_directories(${t} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    endforeach()
    if(SHIMMY_GUI_READY AND UNIX AND NOT APPLE)
        # The dialog test drives the real Linux dialog session on a scripted fake backend.
        target_compile_definitions(test_shimmy_dialog PRIVATE SHIMMY_TEST_LINUX_DIALOG=1)
    endif()

    if(SHIMMY_GUI_READY AND UNIX AND NOT APPLE)
        # A fake backend module proves the real dlopen loader and the fallback order.
        add_library(test_shimmy_fake_backend MODULE tests/test_shimmy_fake_backend.c)
        set_target_properties(test_shimmy_fake_backend PROPERTIES PREFIX "" C_VISIBILITY_PRESET hidden)
        target_include_directories(test_shimmy_fake_backend PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
        target_compile_options(test_shimmy_fake_backend PRIVATE -Wall -Wextra -Werror)

        set(SHIMMY_BACKEND_TEST_ARGS $<TARGET_FILE:test_shimmy_fake_backend>)
        if(TARGET shimmy_backend_x11)
            list(APPEND SHIMMY_BACKEND_TEST_ARGS $<TARGET_FILE:shimmy_backend_x11>)
        endif()
        shimmy_add_c_test(test_shimmy_linux_backend tests/test_shimmy_linux_backend.c ${SHIMMY_BACKEND_TEST_ARGS})
        target_include_directories(test_shimmy_linux_backend PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        add_dependencies(test_shimmy_linux_backend test_shimmy_fake_backend)
        if(TARGET shimmy_backend_x11)
            add_dependencies(test_shimmy_linux_backend shimmy_backend_x11)
            target_compile_definitions(test_shimmy_linux_backend PRIVATE SHIMMY_LINUX_X11_PLUGIN=1)
        else()
            target_compile_definitions(test_shimmy_linux_backend PRIVATE SHIMMY_LINUX_X11_PLUGIN=0)
        endif()

        # The core binaries must run on a system with zero X11 libraries installed.
        set(SHIMMY_NO_X11_BINARIES $<TARGET_FILE:test_shimmy_linux_backend>)
        if(TARGET minimal_installer)
            list(APPEND SHIMMY_NO_X11_BINARIES $<TARGET_FILE:minimal_installer>)
        endif()
        set(SHIMMY_X11_EXPECTED "")
        if(TARGET shimmy_backend_x11)
            set(SHIMMY_X11_EXPECTED $<TARGET_FILE:shimmy_backend_x11>)
        endif()
        add_test(NAME test_shimmy_core_links_no_x11
            COMMAND ${CMAKE_COMMAND}
                "-DBINARIES=${SHIMMY_NO_X11_BINARIES}"
                "-DEXPECT_X11=${SHIMMY_X11_EXPECTED}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/ShimmyCheckNoX11.cmake"
        )
    endif()

    if(TARGET shimmy_pack_run)
        shimmy_add_c_test(test_shimmy_run_bundle tests/test_shimmy_run_bundle.c $<TARGET_FILE:shimmy_pack_run>)
    endif()

    if(SHIMMY_BUILD_ANDROID_TESTS AND NOT CMAKE_CROSSCOMPILING)
        find_program(SHIMMY_JAVAC javac)
        find_program(SHIMMY_JAVA java)
        if(SHIMMY_JAVAC AND SHIMMY_JAVA)
            set(SHIMMY_ANDROID_CLASSES_DIR "${CMAKE_CURRENT_BINARY_DIR}/android_jvm_classes")
            set(SHIMMY_ANDROID_JVM_SOURCES
                "${CMAKE_CURRENT_SOURCE_DIR}/android/java/io/shimmy/installer/ShimmyAndroidConfig.java"
                "${CMAKE_CURRENT_SOURCE_DIR}/android/java/io/shimmy/installer/ShimmyVersion.java"
                "${CMAKE_CURRENT_SOURCE_DIR}/android/java/io/shimmy/installer/ShimmyWizardState.java"
                "${CMAKE_CURRENT_SOURCE_DIR}/android/java/io/shimmy/installer/ShimmyMediaExtractor.java"
                "${CMAKE_CURRENT_SOURCE_DIR}/android/java/io/shimmy/installer/ShimmyNativeExtractor.java"
                "${CMAKE_CURRENT_SOURCE_DIR}/android/java/io/shimmy/installer/ShimmyApkZipBuilder.java"
                "${CMAKE_CURRENT_SOURCE_DIR}/android/java/io/shimmy/installer/ShimmyLocalSigningKey.java"
                "${CMAKE_CURRENT_SOURCE_DIR}/android/java/io/shimmy/installer/ShimmyApkV2Signer.java"
                "${CMAKE_CURRENT_SOURCE_DIR}/android/java/io/shimmy/installer/ShimmyCrashReport.java"
                "${CMAKE_CURRENT_SOURCE_DIR}/android/java/io/shimmy/installer/ShimmyCrashStore.java"
                "${CMAKE_CURRENT_SOURCE_DIR}/android/java/io/shimmy/installer/ShimmyUninstallPlan.java"
                "${CMAKE_CURRENT_SOURCE_DIR}/android/tests/ShimmyAndroidTests.java"
            )
            add_custom_command(
                OUTPUT "${SHIMMY_ANDROID_CLASSES_DIR}/ShimmyAndroidTests.class"
                COMMAND ${CMAKE_COMMAND} -E make_directory "${SHIMMY_ANDROID_CLASSES_DIR}"
                COMMAND "${SHIMMY_JAVAC}" --release 11 -d "${SHIMMY_ANDROID_CLASSES_DIR}" ${SHIMMY_ANDROID_JVM_SOURCES}
                DEPENDS ${SHIMMY_ANDROID_JVM_SOURCES}
                COMMENT "Compiling Shimmy Android pure-JVM helper tests"
                VERBATIM
            )
            add_custom_target(shimmy_android_jvm_tests ALL
                DEPENDS "${SHIMMY_ANDROID_CLASSES_DIR}/ShimmyAndroidTests.class"
            )
            add_test(
                NAME test_shimmy_android_jvm
                COMMAND "${SHIMMY_JAVA}" -cp "${SHIMMY_ANDROID_CLASSES_DIR}" ShimmyAndroidTests
            )
        endif()
    endif()
endif()
