# SPDX-License-Identifier: MIT
# Packages a single disc NativeActivity port and a multi ROM SDL port with
# cmake/ShimmyAndroidApk.cmake, then reads back what landed in both installers and game templates.
#   cmake -DANDROID_SDK=<sdk> -DWORK=<scratch> -P tests/android/shimmy_android_apk_test.cmake
cmake_minimum_required(VERSION 3.18)
get_filename_component(SHIMMY "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
include("${SHIMMY}/cmake/ShimmyAndroidApk.cmake")

if(NOT WORK OR NOT ANDROID_SDK)
    message(FATAL_ERROR "Pass -DANDROID_SDK=<sdk> -DWORK=<scratch dir>")
endif()
file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}/libs" "${WORK}/docs" "${WORK}/out")
foreach(lib libdutyfree2000 libdfinstaller libSDL3 libmain libmwinstaller)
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

# Single disc NativeActivity port, DutyFree2000 shaped, signed with a throwaway key.
shimmy_android_apk(
    WORK_DIR "${WORK}/df" OUTPUT "${WORK}/out/DutyFree2000Installer.apk"
    GAME_TEMPLATE_OUTPUT "${WORK}/out/df-game-template.apk"
    ANDROID_SDK "${ANDROID_SDK}"
    VERSION_NAME 1.4.0 VERSION_CODE 14
    GAME_ID dutyfree2000 TITLE DutyFree2000
    INSTALLER_PACKAGE_ID org.dutyfree2000.installer GAME_PACKAGE_ID org.dutyfree2000
    MEDIA_LABEL "TimeSplitters disc image" MEDIA_EXTENSIONS iso bin chd
    LOGO_PNG "${icon}" GAME_ICON_PNG "${icon}" INSTALLER_ICON_PNG "${icon}"
    ISSUE_URL "https://example.org/dutyfree2000/issues/new"
    INSTALLER_NATIVE_LIBRARY dfinstaller INSTALLER_NATIVE_LIBS "${WORK}/libs/libdfinstaller.so"
    GAME_ACTIVITY NATIVE GAME_NATIVE_LIBRARY dutyfree2000 GAME_NATIVE_LIBS "${WORK}/libs/libdutyfree2000.so"
    CAPTURE_STDERR_LOG UNPACK_ASSET_DIR edition UNPACK_MARKER_FILE disc.bin
    GENERATED_KEY)

# Multi ROM SDL port, MonkeyWars shaped, signed with a PKCS12 release keystore.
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
    WORK_DIR "${WORK}/mw" OUTPUT "${WORK}/out/MonkeyWarsInstaller.apk"
    GAME_TEMPLATE_OUTPUT "${WORK}/out/mw-game-template.apk"
    ANDROID_SDK "${ANDROID_SDK}"
    VERSION_NAME 2.0.0 VERSION_CODE 20
    GAME_ID monkeywars TITLE MonkeyWars
    INSTALLER_PACKAGE_ID org.monkeywars.installer GAME_PACKAGE_ID org.monkeywars.game
    ACCENT_RGB 0xC76B12 MEDIA_LABEL "N64 ROM" MEDIA_EXTENSIONS .z64 .n64 .v64 .zip MULTI_MEDIA
    GAME_ICON_PNG "${icon}" GENERATED_APK_NAME MonkeyWars.apk SIGNING_NAME "MonkeyWars Local Installer"
    SUPPORT_URL "https://example.org/support"
    INSTALLER_NATIVE_LIBRARY mwinstaller
    INSTALLER_NATIVE_LIBS "arm64-v8a=${WORK}/libs/libmwinstaller.so" "x86_64=${WORK}/libs/libmwinstaller.so"
    GAME_ACTIVITY SDL SDL_JAVA_DIR "${SHIMMY}/android/tests/stubs/sdl"
    GAME_NATIVE_LIBS "arm64-v8a=${WORK}/libs/libSDL3.so" "arm64-v8a=${WORK}/libs/libmain.so"
        "x86_64=${WORK}/libs/libSDL3.so" "x86_64=${WORK}/libs/libmain.so"
    GAME_ASSET_DIRS "docs=${WORK}/docs"
    GAME_FEATURES_XML "<uses-feature android:glEsVersion=\"0x00030000\" android:required=\"true\" />"
    KEYSTORE "${WORK}/release.p12" KEYSTORE_PASSWORD_ENV SHIMMY_TEST_STOREPASS KEY_ALIAS release)

foreach(port df mw)
    set(x "${WORK}/x/${port}")
    if(port STREQUAL "df")
        file(ARCHIVE_EXTRACT INPUT "${WORK}/out/DutyFree2000Installer.apk" DESTINATION "${x}/installer")
    else()
        file(ARCHIVE_EXTRACT INPUT "${WORK}/out/MonkeyWarsInstaller.apk" DESTINATION "${x}/installer")
    endif()
    file(ARCHIVE_EXTRACT INPUT "${x}/installer/assets/game-template.apk" DESTINATION "${x}/game")
    file(SHA256 "${x}/installer/assets/game-template.apk" inner)
    file(SHA256 "${WORK}/out/${port}-game-template.apk" outer)
    expect("${port}: GAME_TEMPLATE_OUTPUT is the template the installer carries" inner STREQUAL outer)
    dump_manifest("${x}/installer/assets/game-template.apk" "${x}/game.manifest.txt")
    if(port STREQUAL "df")
        dump_manifest("${WORK}/out/DutyFree2000Installer.apk" "${x}/installer.manifest.txt")
    else()
        dump_manifest("${WORK}/out/MonkeyWarsInstaller.apk" "${x}/installer.manifest.txt")
    endif()
    expect_contains("${x}/installer.manifest.txt" "io.shimmy.installer.ShimmyInstallerActivity"
        "${port}: installer manifest names ShimmyInstallerActivity")
    expect_contains("${x}/installer.manifest.txt" "io.shimmy.installer.ShimmyUninstallActivity"
        "${port}: installer manifest names ShimmyUninstallActivity")
    expect_contains("${x}/installer.manifest.txt" "io.shimmy.installer.action.UNINSTALL"
        "${port}: uninstall Activity answers the installer's Uninstall button")
    dex_has("${x}/installer/classes.dex" "io\\.shimmy\\.installer\\.action\\.UNINSTALL" inst_uninstall_action)
    expect("${port}: installer DEX starts the uninstall action" inst_uninstall_action)
    expect_contains("${x}/installer.manifest.txt" "REQUEST_INSTALL_PACKAGES" "${port}: installer may install")
    expect_contains("${x}/game.manifest.txt" "io.shimmy.installer.ShimmyLaunchActivity"
        "${port}: game launcher is ShimmyLaunchActivity")
    expect_contains("${x}/game.manifest.txt" "hasFragileUserData" "${port}: game keeps fragile user data")
    expect_contains("${x}/game.manifest.txt" "extractNativeLibs" "${port}: game keeps libraries in the APK")
    expect_contains("${x}/game.manifest.txt" "screenOrientation" "${port}: game sets an orientation")
    expect_lacks("${x}/game.manifest.txt" "uses-permission" "${port}: game asks for no permission")
    dex_has("${x}/installer/classes.dex" "Lio/shimmy/installer/ShimmyInstallerActivity;" inst_has)
    expect("${port}: installer DEX holds the installer Activity" inst_has)
endforeach()

set(df "${WORK}/x/df")
set(mw "${WORK}/x/mw")
expect_contains("${df}/installer/assets/shimmy-installer.properties" "gameId=dutyfree2000" "df: installer props")
expect_contains("${df}/installer/assets/shimmy-installer.properties" "mediaExtensions=iso,bin,chd" "df: extensions")
expect_contains("${df}/installer/assets/shimmy-installer.properties" "multiMedia=false" "df: single media")
expect_contains("${df}/installer/assets/shimmy-installer.properties" "nativeLibrary=dfinstaller" "df: extractor")
expect_contains("${df}/installer/assets/shimmy-installer.properties" "logoAsset=icon.png" "df: logo asset")
expect("df: logo and game icon assets ship" EXISTS "${df}/installer/assets/icon.png"
    AND EXISTS "${df}/installer/assets/shimmy-game-icon.png")
expect("df: installer library ships" EXISTS "${df}/installer/lib/arm64-v8a/libdfinstaller.so")
expect_contains("${df}/game/assets/shimmy-game.properties" "unpackAssetDir=edition" "df: unpack dir")
expect_contains("${df}/game/assets/shimmy-game.properties" "unpackMarkerFile=disc.bin" "df: unpack marker")
expect_contains("${df}/game/assets/shimmy-game.properties" "captureStderrLog=true" "df: stderr capture")
expect_contains("${df}/game/assets/shimmy-game.properties"
    "targetActivityClass=io.shimmy.installer.ShimmyNativeGameActivity" "df: native target")
expect_contains("${df}/game.manifest.txt" "android.app.lib_name" "df: NativeActivity names its library")
expect_contains("${df}/game.manifest.txt" "io.shimmy.installer.ShimmyNativeGameActivity" "df: native Activity")
expect("df: game library ships" EXISTS "${df}/game/lib/arm64-v8a/libdutyfree2000.so")
dex_has("${df}/game/classes.dex" "Lio/shimmy/installer/ShimmyNativeGameActivity;" df_native)
dex_has("${df}/game/classes.dex" "Lio/shimmy/installer/ShimmySdlGameActivity;" df_sdl)
expect("df: game DEX holds the native Activity and no SDL Activity" df_native AND NOT df_sdl)

expect_contains("${mw}/installer/assets/shimmy-installer.properties" "multiMedia=true" "mw: multi media")
expect_contains("${mw}/installer/assets/shimmy-installer.properties" "mediaExtensions=.z64,.n64,.v64,.zip"
    "mw: extensions")
expect_contains("${mw}/installer/assets/shimmy-installer.properties" "accentRgb=0xC76B12" "mw: accent")
expect_contains("${mw}/installer/assets/shimmy-installer.properties" "generatedApkName=MonkeyWars.apk" "mw: APK name")
expect_contains("${mw}/installer/assets/shimmy-installer.properties" "signingName=MonkeyWars Local Installer"
    "mw: signing name")
expect_lacks("${mw}/installer/assets/shimmy-installer.properties" "logoAsset=" "mw: no logo, no logo key")
expect_contains("${mw}/game/assets/shimmy-game.properties"
    "targetActivityClass=io.shimmy.installer.ShimmySdlGameActivity" "mw: SDL target")
expect_lacks("${mw}/game/assets/shimmy-game.properties" "unpackAssetDir" "mw: no unpack")
expect_contains("${mw}/game.manifest.txt" "io.shimmy.installer.ShimmySdlGameActivity" "mw: SDL Activity")
expect_contains("${mw}/game.manifest.txt" "glEsVersion" "mw: GLES feature")
expect_lacks("${mw}/game.manifest.txt" "android.app.lib_name" "mw: no NativeActivity library")
expect("mw: SDL libraries and extra assets ship across both ABIs"
    EXISTS "${mw}/installer/lib/arm64-v8a/libmwinstaller.so"
    AND EXISTS "${mw}/installer/lib/x86_64/libmwinstaller.so"
    AND EXISTS "${mw}/game/lib/arm64-v8a/libSDL3.so"
    AND EXISTS "${mw}/game/lib/arm64-v8a/libmain.so"
    AND EXISTS "${mw}/game/lib/x86_64/libSDL3.so"
    AND EXISTS "${mw}/game/lib/x86_64/libmain.so"
    AND EXISTS "${mw}/game/assets/docs/readme.txt")
expect("mw: launcher icon resource ships" EXISTS "${mw}/game/res/mipmap-xxxhdpi-v4/ic_launcher.png")
dex_has("${mw}/game/classes.dex" "Lio/shimmy/installer/ShimmySdlGameActivity;" mw_sdl)
dex_has("${mw}/game/classes.dex" "Lorg/libsdl/app/SDLActivity;" mw_sdl_base)
expect("mw: game DEX holds the SDL Activity and SDL3 Java" mw_sdl AND mw_sdl_base)

# Refusals name the field.
execute_process(COMMAND "${CMAKE_COMMAND}" "-DSHIMMY_APK_ARGS=WORK_DIR;${WORK}/bad;OUTPUT;${WORK}/bad.apk"
    -P "${SHIMMY}/cmake/ShimmyAndroidApk.cmake" RESULT_VARIABLE rc ERROR_VARIABLE err OUTPUT_QUIET)
string(FIND "${err}" "VERSION_NAME is required" at)
expect("script mode refuses a missing field by name" NOT rc EQUAL 0 AND at GREATER_EQUAL 0)
