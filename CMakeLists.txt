# SPDX-License-Identifier: MIT
cmake_minimum_required(VERSION 3.16)
project(Shimmy VERSION 0.1.0 LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

option(SHIMMY_BUILD_GUI "Build native desktop 2-pane GUI backend (X11 on Linux, Win32 on Windows)" ON)
option(SHIMMY_ENABLE_FREETYPE "Use FreeType and Fontconfig for anti-aliased text when available" ON)
option(SHIMMY_BUILD_EXAMPLES "Build minimal example consumer targets" ON)
option(SHIMMY_BUILD_ANDROID_TESTS "Build and run pure-JVM Android helper unit tests when javac/java are found" ON)

set(SHIMMY_SOURCES
    src/shimmy_version.c
    src/shimmy_desktop.c
    src/shimmy_wizard.c
    src/shimmy_render.c
)

set(SHIMMY_GUI_READY OFF)
if(SHIMMY_BUILD_GUI)
    if(WIN32)
        list(APPEND SHIMMY_SOURCES src/shimmy_win32.c)
        set(SHIMMY_GUI_READY ON)
    elseif(UNIX AND NOT APPLE)
        find_package(X11)
        find_package(Threads REQUIRED)
        if(X11_FOUND)
            list(APPEND SHIMMY_SOURCES src/shimmy_linux_x11.c)
            set(SHIMMY_GUI_READY ON)
        endif()
    endif()
endif()

add_library(shimmy STATIC ${SHIMMY_SOURCES})
target_include_directories(shimmy PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)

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
        target_link_libraries(shimmy PUBLIC X11::X11 Threads::Threads)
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

        if(TARGET shimmy_pack_run)
            shimmy_add_run_bundle(
                TARGET minimal_game_run_bundle
                OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/minimal-game-1.0.0.run"
                INSTALLER minimal_installer
                GAME_BINARY minimal_game
                GAME_ID "minimal-game"
                VERSION "1.0.0"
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
    shimmy_add_c_test(test_shimmy_wizard tests/test_shimmy_wizard.c)
    shimmy_add_c_test(test_shimmy_render tests/test_shimmy_render.c)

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
