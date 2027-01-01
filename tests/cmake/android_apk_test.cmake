# SPDX-License-Identifier: MIT
# cmake/ShimmyAndroidApk.cmake with stand-ins for the SDK, the programs and the files: the config and
# manifest values it writes, the libraries and entries it hands the packer, how it signs and what it
# refuses. CI packages real APKs with tests/android/shimmy_android_apk_test.cmake.
#   cmake -P tests/cmake/android_apk_test.cmake
cmake_minimum_required(VERSION 3.25)
get_filename_component(root "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
file(READ "${root}/android/templates/AndroidManifest.game.xml.in" manifest_template)
set(work "${CMAKE_CURRENT_LIST_DIR}/fixtures")
include("${root}/cmake/ShimmyAndroidApk.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/recorder.cmake")

# The SDK and the JDK are names. No strip tool is needed, since no stand-in library is an ELF file.
function(_shimmy_apk_tools prefix)
    set(${prefix}_AAPT2 aapt2 PARENT_SCOPE)
    set(${prefix}_D8_JAR d8.jar PARENT_SCOPE)
    set(${prefix}_APKSIGNER_JAR apksigner.jar PARENT_SCOPE)
    set(${prefix}_JAR android.jar PARENT_SCOPE)
    set(${prefix}_JAVAC javac PARENT_SCOPE)
    set(${prefix}_JAVA java PARENT_SCOPE)
endfunction()
function(_shimmy_apk_find_strip prefix out)
    set(${out} "" PARENT_SCOPE)
endfunction()
set(SHIMMY_APK_KEYTOOL keytool)

function(configure_file input output)
    string(CONCAT line
        "${output}: package=${SHIMMY_PACKAGE_ID} title=${SHIMMY_TITLE} code=${SHIMMY_VERSION_CODE}"
        " version=${SHIMMY_VERSION_NAME} min=${SHIMMY_MIN_SDK} activity=${SHIMMY_GAME_ACTIVITY}"
        " meta=${SHIMMY_GAME_ACTIVITY_META} features=${SHIMMY_GAME_FEATURES} icon=${SHIMMY_ICON_ATTRIBUTE}"
        " extract=${SHIMMY_EXTRACT_NATIVE_LIBS}\n")
    set_property(GLOBAL APPEND_STRING PROPERTY MANIFEST "${line}")
endfunction()

set_property(GLOBAL PROPERTY LISTED "/java/Shimmy.java")
set_property(GLOBAL PROPERTY READ "00")

function(package)
    forget()
    set_property(GLOBAL PROPERTY MANIFEST "")
    shimmy_android_apk(WORK_DIR "${work}" OUTPUT /out/game.apk VERSION_NAME 1.4.0 VERSION_CODE 14
        GAME_ID quillmoor TITLE "Duty & <Free>" PACKAGE_ID org.quillmoor ${ARGN})
endfunction()

package(GAME_ACTIVITY NATIVE GAME_NATIVE_LIBRARY quillmoor GAME_NATIVE_LIBS /libs/libquillmoor.so
    CAPTURE_STDERR_LOG TEST_KEY ICON_PNG /icon.png)
expect_nothing_refused("a NativeActivity port packages")
foreach(line "gameId=quillmoor\n" "captureStderrLog=true\n" "accentRgb=0x2563EB\n"
             "targetActivityClass=io.shimmy.installer.ShimmyNativeGameActivity\n")
    expect_in("WROTE_shimmy-game.properties" "${line}" "the config holds ${line}")
endforeach()
foreach(key extractorLibrary mediaLabel mediaExtensions multiMedia dataDir dataMarkerFile packSchemaVersion issueUrl)
    expect_not_in("WROTE_shimmy-game.properties" "${key}" "the config holds no ${key}")
endforeach()
expect_in(MANIFEST "package=org.quillmoor title=Duty &amp; &lt;Free> code=14 version=1.4.0 min=26" "the manifest values")
expect_in(MANIFEST "android:name=\"android.app.lib_name\" android:value=\"quillmoor\"" "a NativeActivity names its library")
expect_in(MANIFEST "icon=android:icon=\"@mipmap/ic_launcher\" extract=false" "the icon ships and the libraries stay in the APK")
expect_in(RAN "--lib arm64-v8a=/libs/libquillmoor.so --native-libs stored" "the game library is stored")
expect_in(RAN "--entry classes.dex --entry assets/shimmy-game.properties --entry lib/arm64-v8a/libquillmoor.so"
          "the APK is checked for its entries")
expect_in(RAN "keytool -genkeypair" "a test key is made")
expect_in(RAN "--ks-pass env:SHIMMY_APK_TEST_KEY_PASS --ks-key-alias test" "the APK is signed with the test key")
expect_in(RAN "apksigner.jar verify" "the signature is verified")

package(GAME_ACTIVITY SDL SDL_JAVA_DIR /sdl ACCENT_RGB 0xC76B12 GAME_ASSET_DIRS docs=/docs
    GAME_FEATURES_XML "<uses-feature />" KEYSTORE /release.p12 KEYSTORE_PASSWORD_ENV STOREPASS KEY_ALIAS release
    GAME_NATIVE_LIBS arm64-v8a=/libs/libSDL3.so x86_64=/libs/libmain.so COMPRESS_NATIVE_LIBS)
expect_nothing_refused("an SDL port packages")
expect_in("WROTE_shimmy-game.properties" "accentRgb=0xC76B12\n" "the accent")
expect_in("WROTE_shimmy-game.properties" "targetActivityClass=io.shimmy.installer.ShimmySdlGameActivity\n" "the SDL target")
expect_not_in(MANIFEST "lib_name" "an SDL port names no NativeActivity library")
expect_in(MANIFEST "features=<uses-feature /> icon= extract=true" "features ship and a port with no icon ships none")
expect_in(RAN "--asset-dir docs=/docs --lib arm64-v8a=/libs/libSDL3.so --lib x86_64=/libs/libmain.so --native-libs deflated"
          "both ABIs and the extra assets ship")
expect_in(RAN "--ks /release.p12 --ks-pass env:STOREPASS --ks-key-alias release" "the release key signs")
expect_not_in(RAN "keytool" "no test key is made for a release")

foreach(banned uses-permission REQUEST_INSTALL_PACKAGES REQUEST_DELETE_PACKAGES "<provider" profileable debuggable testOnly
               ShimmySetupActivity)
    string(FIND "${manifest_template}" "${banned}" at)
    if(at GREATER_EQUAL 0)
        _message(FATAL_ERROR "FAIL: the manifest template holds ${banned}")
    endif()
endforeach()
foreach(needed io.shimmy.installer.ShimmyLaunchActivity io.shimmy.installer.ShimmyCrashReportActivity
               io.shimmy.installer.ShimmyPickFileActivity hasFragileUserData
               extractNativeLibs screenOrientation)
    string(FIND "${manifest_template}" "${needed}" at)
    if(at LESS 0)
        _message(FATAL_ERROR "FAIL: the manifest template lacks ${needed}")
    endif()
endforeach()

# The game starts landscape, turns with the device sensor under a system rotation lock, and a
# rotation or resize recreates no Activity.
string(FIND "${manifest_template}" "android:screenOrientation=\"sensorLandscape\"" at)
if(at LESS 0)
    _message(FATAL_ERROR "FAIL: the game Activity is not sensorLandscape")
endif()
string(REGEX MATCHALL "android:configChanges=\"[^\"]*\"" handlers "${manifest_template}")
list(LENGTH handlers count)
if(NOT count EQUAL 3)
    _message(FATAL_ERROR "FAIL: the game, the picker and the crash report each set configChanges, found ${count}")
endif()
foreach(handler IN LISTS handlers)
    string(REGEX REPLACE "^.*=\"(.*)\"$" "\\1" values "${handler}")
    string(REPLACE "|" ";" values "${values}")
    foreach(change orientation screenSize screenLayout smallestScreenSize density keyboard keyboardHidden
                   uiMode layoutDirection)
        if(NOT change IN_LIST values)
            _message(FATAL_ERROR "FAIL: ${handler} lacks ${change}")
        endif()
    endforeach()
endforeach()

set(native GAME_ACTIVITY NATIVE GAME_NATIVE_LIBRARY g GAME_NATIVE_LIBS /libs/libg.so)
function(expect_refused needle)
    package(${ARGN})
    expect_in(REFUSED "${needle}" "${needle}")
endfunction()

expect_refused("unknown arguments" ${native} TEST_KEY EXTRACTOR_LIBRARY x)
expect_refused("unknown arguments" ${native} TEST_KEY MEDIA_LABEL x)
expect_refused("unknown arguments" ${native} TEST_KEY DATA_DIR x)
expect_refused("GAME_NATIVE_LIBRARY is required" GAME_ACTIVITY NATIVE GAME_NATIVE_LIBS /libs/libg.so TEST_KEY)
expect_refused("GAME_ACTIVITY is NATIVE or SDL" GAME_ACTIVITY UNITY GAME_NATIVE_LIBS /libs/libg.so TEST_KEY)
expect_refused("use KEYSTORE or TEST_KEY, not both" ${native} TEST_KEY KEYSTORE /k KEYSTORE_PASSWORD_ENV P)
expect_refused("set KEYSTORE with KEYSTORE_PASSWORD_ENV, or TEST_KEY" ${native})
expect_refused("KEYSTORE needs KEYSTORE_PASSWORD_ENV" ${native} KEYSTORE /k)
forget()
shimmy_android_apk(WORK_DIR "${work}" OUTPUT /out/game.apk VERSION_CODE x GAME_ID g TITLE G PACKAGE_ID p ${native} TEST_KEY)
expect_in(REFUSED "VERSION_NAME is required" "a missing field is named")
expect_in(REFUSED "VERSION_CODE must be an integer" "a version code that is no number is refused")
