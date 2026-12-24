# SPDX-License-Identifier: MIT
# Packages a NativeActivity port and an SDL port with
# cmake/ShimmyAndroidApk.cmake, then reads back what landed in each single game APK.
#   cmake -DANDROID_SDK=<sdk> -DWORK=<scratch> -P tests/android/shimmy_android_apk_test.cmake
cmake_minimum_required(VERSION 3.18)
get_filename_component(SHIMMY "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
include("${SHIMMY}/cmake/ShimmyAndroidApk.cmake")

if(NOT WORK OR NOT ANDROID_SDK)
    message(FATAL_ERROR "Pass -DANDROID_SDK=<sdk> -DWORK=<scratch dir>")
endif()
file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}/libs" "${WORK}/docs" "${WORK}/out")
foreach(lib libdutyfree2000 libSDL3 libmain)
    file(WRITE "${WORK}/libs/${lib}.so" "${lib} stand-in\n")
endforeach()
file(WRITE "${WORK}/docs/readme.txt" "controls\n")
set(icon "${CMAKE_CURRENT_LIST_DIR}/icon.png")
_shimmy_apk_newest(build_tools "${ANDROID_SDK}/build-tools/*")
set(aapt2 "${build_tools}/aapt2")

function(expect cond_text)
    if(NOT (${ARGN}))
        message(SEND_ERROR "FAIL: ${cond_text}")
    else()
        message(STATUS "ok: ${cond_text}")
    endif()
endfunction()

function(expect_contains file needle what)
    file(READ "${file}" body)
    string(FIND "${body}" "${needle}" at)
    if(at LESS 0)
        message(SEND_ERROR "FAIL: ${what}: ${file} lacks ${needle}")
    else()
        message(STATUS "ok: ${what}")
    endif()
endfunction()

function(expect_lacks file needle what)
    file(READ "${file}" body)
    string(FIND "${body}" "${needle}" at)
    if(at GREATER_EQUAL 0)
        message(SEND_ERROR "FAIL: ${what}: ${file} holds ${needle}")
    else()
        message(STATUS "ok: ${what}")
    endif()
endfunction()

function(dump_manifest apk out)
    execute_process(COMMAND "${aapt2}" dump xmltree --file AndroidManifest.xml "${apk}"
        OUTPUT_FILE "${out}" RESULT_VARIABLE rc)
    if(NOT rc EQUAL 0)
        message(FATAL_ERROR "aapt2 dump failed for ${apk}")
    endif()
endfunction()

function(dex_has dex descriptor out)
    file(STRINGS "${dex}" hits REGEX "${descriptor}")
    if(hits)
        set(${out} TRUE PARENT_SCOPE)
    else()
        set(${out} FALSE PARENT_SCOPE)
    endif()
endfunction()

# NativeActivity port with a launcher icon, signed with the test key.
shimmy_android_apk(
    WORK_DIR "${WORK}/df" OUTPUT "${WORK}/out/DutyFree2000.apk"
    ANDROID_SDK "${ANDROID_SDK}"
    VERSION_NAME 1.4.0 VERSION_CODE 14
    GAME_ID dutyfree2000 TITLE DutyFree2000 PACKAGE_ID org.dutyfree2000
    ICON_PNG "${icon}"
    ISSUE_URL "https://example.org/dutyfree2000/issues/new"
    GAME_ACTIVITY NATIVE GAME_NATIVE_LIBRARY dutyfree2000 GAME_NATIVE_LIBS "${WORK}/libs/libdutyfree2000.so"
    CAPTURE_STDERR_LOG
    TEST_KEY)

# SDL port for two ABIs with no icon, signed with a PKCS12 release keystore.
find_program(keytool keytool HINTS "$ENV{JAVA_HOME}/bin")
if(NOT keytool)
    message(FATAL_ERROR "keytool is required for the keystore case")
endif()
set(ENV{SHIMMY_TEST_STOREPASS} "shimmy-test-pass")
execute_process(COMMAND "${keytool}" -genkeypair -keystore "${WORK}/release.p12" -storetype PKCS12
    -storepass:env SHIMMY_TEST_STOREPASS -alias release -keyalg RSA -keysize 2048 -validity 2
    -dname "CN=Release Test" RESULT_VARIABLE rc OUTPUT_QUIET ERROR_QUIET)
expect("keytool made a release keystore" rc EQUAL 0)
shimmy_android_apk(
    WORK_DIR "${WORK}/mw" OUTPUT "${WORK}/out/MonkeyWars.apk"
    ANDROID_SDK "${ANDROID_SDK}"
    VERSION_NAME 2.0.0 VERSION_CODE 20
    GAME_ID monkeywars TITLE MonkeyWars PACKAGE_ID org.monkeywars.game
    ACCENT_RGB 0xC76B12
    GAME_ACTIVITY SDL SDL_JAVA_DIR "${SHIMMY}/android/tests/stubs/sdl"
    GAME_NATIVE_LIBS "arm64-v8a=${WORK}/libs/libSDL3.so" "arm64-v8a=${WORK}/libs/libmain.so"
        "x86_64=${WORK}/libs/libSDL3.so" "x86_64=${WORK}/libs/libmain.so"
    GAME_ASSET_DIRS "docs=${WORK}/docs"
    GAME_FEATURES_XML "<uses-feature android:glEsVersion=\"0x00030000\" android:required=\"true\" />"
    KEYSTORE "${WORK}/release.p12" KEYSTORE_PASSWORD_ENV SHIMMY_TEST_STOREPASS KEY_ALIAS release)

foreach(port df mw)
    set(x "${WORK}/x/${port}")
    if(port STREQUAL "df")
        set(apk "${WORK}/out/DutyFree2000.apk")
    else()
        set(apk "${WORK}/out/MonkeyWars.apk")
    endif()
    file(ARCHIVE_EXTRACT INPUT "${apk}" DESTINATION "${x}/apk")
    file(GLOB nested LIST_DIRECTORIES false "${x}/apk/assets/*.apk")
    expect("${port}: the APK carries no nested APK" NOT nested)
    dump_manifest("${apk}" "${x}/manifest.txt")
    expect_contains("${x}/manifest.txt" "io.shimmy.installer.ShimmyLaunchActivity"
        "${port}: launcher is ShimmyLaunchActivity")
    expect_contains("${x}/manifest.txt" "io.shimmy.installer.ShimmyCrashReportActivity"
        "${port}: crash report ships in the game APK")
    expect_contains("${x}/manifest.txt" "hasFragileUserData" "${port}: game keeps fragile user data")
    expect_contains("${x}/manifest.txt" "extractNativeLibs" "${port}: game keeps libraries in the APK")
    expect_contains("${x}/manifest.txt" "screenOrientation" "${port}: game sets an orientation")
    foreach(banned uses-permission REQUEST_INSTALL_PACKAGES REQUEST_DELETE_PACKAGES provider profileable
                   debuggable testOnly ShimmySetupActivity)
        expect_lacks("${x}/manifest.txt" "${banned}" "${port}: manifest holds no ${banned}")
    endforeach()
    dex_has("${x}/apk/classes.dex" "Lio/shimmy/installer/ShimmyLaunchActivity;" has_launch)
    dex_has("${x}/apk/classes.dex" "Lio/shimmy/installer/ShimmySetupActivity;" has_setup)
    dex_has("${x}/apk/classes.dex" "Extractor;" has_extractor)
    dex_has("${x}/apk/classes.dex" "Lio/shimmy/installer/ShimmyApkPack;" has_pack)
    dex_has("${x}/apk/classes.dex" "PackageInstaller" has_installer)
    expect("${port}: DEX holds the launcher and no media setup, APK builder or package installer"
        has_launch AND NOT has_setup AND NOT has_extractor AND NOT has_pack AND NOT has_installer)
    foreach(key extractorLibrary mediaLabel mediaExtensions multiMedia dataDir dataMarkerFile packSchemaVersion)
        expect_lacks("${x}/apk/assets/shimmy-game.properties" "${key}" "${port}: props hold no ${key}")
    endforeach()
endforeach()

set(df "${WORK}/x/df")
set(mw "${WORK}/x/mw")
set(dfp "${df}/apk/assets/shimmy-game.properties")
set(mwp "${mw}/apk/assets/shimmy-game.properties")
expect_contains("${dfp}" "gameId=dutyfree2000" "df: props")
expect_contains("${dfp}" "captureStderrLog=true" "df: stderr capture")
expect_contains("${dfp}" "targetActivityClass=io.shimmy.installer.ShimmyNativeGameActivity" "df: native target")
expect("df: launcher icon resource ships" EXISTS "${df}/apk/res/mipmap-xxxhdpi-v4/ic_launcher.png")
expect("df: the game library ships" EXISTS "${df}/apk/lib/arm64-v8a/libdutyfree2000.so")
expect_contains("${df}/manifest.txt" "android.app.lib_name" "df: NativeActivity names its library")
expect_contains("${df}/manifest.txt" "io.shimmy.installer.ShimmyNativeGameActivity" "df: native Activity")
dex_has("${df}/apk/classes.dex" "Lio/shimmy/installer/ShimmyNativeGameActivity;" df_native)
dex_has("${df}/apk/classes.dex" "Lio/shimmy/installer/ShimmySdlGameActivity;" df_sdl)
expect("df: DEX holds the native Activity and no SDL Activity" df_native AND NOT df_sdl)

expect_contains("${mwp}" "accentRgb=0xC76B12" "mw: accent")
expect("mw: a port with no icon ships no icon resource" NOT EXISTS "${mw}/apk/res")
expect_contains("${mwp}" "targetActivityClass=io.shimmy.installer.ShimmySdlGameActivity" "mw: SDL target")
expect_contains("${mw}/manifest.txt" "io.shimmy.installer.ShimmySdlGameActivity" "mw: SDL Activity")
expect_contains("${mw}/manifest.txt" "glEsVersion" "mw: GLES feature")
expect_lacks("${mw}/manifest.txt" "android.app.lib_name" "mw: no NativeActivity library")
expect("mw: SDL libraries and extra assets ship across both ABIs"
    EXISTS "${mw}/apk/lib/arm64-v8a/libSDL3.so"
    AND EXISTS "${mw}/apk/lib/arm64-v8a/libmain.so"
    AND EXISTS "${mw}/apk/lib/x86_64/libSDL3.so"
    AND EXISTS "${mw}/apk/lib/x86_64/libmain.so"
    AND EXISTS "${mw}/apk/assets/docs/readme.txt")
dex_has("${mw}/apk/classes.dex" "Lio/shimmy/installer/ShimmySdlGameActivity;" mw_sdl)
dex_has("${mw}/apk/classes.dex" "Lorg/libsdl/app/SDLActivity;" mw_sdl_base)
expect("mw: DEX holds the SDL Activity and SDL3 Java" mw_sdl AND mw_sdl_base)

# Refusals name the field.
foreach(gone "EXTRACTOR_LIBRARY;x" "MEDIA_LABEL;x" "DATA_DIR;x")
    list(GET gone 0 gone_name)
    execute_process(COMMAND "${CMAKE_COMMAND}" "-DSHIMMY_APK_ARGS=${gone}"
        -P "${SHIMMY}/cmake/ShimmyAndroidApk.cmake" RESULT_VARIABLE rc ERROR_VARIABLE err OUTPUT_QUIET)
    string(FIND "${err}" "unknown arguments" at)
    expect("the media argument ${gone_name} is refused" NOT rc EQUAL 0 AND at GREATER_EQUAL 0)
endforeach()
execute_process(COMMAND "${CMAKE_COMMAND}" "-DSHIMMY_APK_ARGS=WORK_DIR;${WORK}/bad;OUTPUT;${WORK}/bad.apk"
    -P "${SHIMMY}/cmake/ShimmyAndroidApk.cmake" RESULT_VARIABLE rc ERROR_VARIABLE err OUTPUT_QUIET)
string(FIND "${err}" "VERSION_NAME is required" at)
expect("script mode refuses a missing field by name" NOT rc EQUAL 0 AND at GREATER_EQUAL 0)
