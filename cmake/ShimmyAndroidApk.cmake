# SPDX-License-Identifier: MIT
#
# Declarative Android packaging for Shimmy ports. A port names its facts and native libraries and
# this file writes assets/shimmy-installer.properties and assets/shimmy-game.properties, renders
# both manifests, compiles Shimmy's Java (and SDL3's, for an SDL game) to DEX with javac and d8,
# compiles and links resources with aapt2, assembles the game template APK and the installer APK,
# signs the installer and verifies both. The port repository carries no Java, no Python and no
# shell script.
#
# Every step runs with execute_process, so call it from a cmake -P packaging script:
#
#   include(<shimmy>/cmake/ShimmyAndroidApk.cmake)
#   shimmy_android_apk(
#     WORK_DIR <dir>  OUTPUT <installer.apk>  [GAME_TEMPLATE_OUTPUT <game-template.apk>]
#     VERSION_NAME 1.2.0  VERSION_CODE 12
#     GAME_ID dutyfree2000  TITLE DutyFree2000
#     INSTALLER_PACKAGE_ID org.dutyfree2000.installer  GAME_PACKAGE_ID org.dutyfree2000
#     [ACCENT_RGB 0x2563EB] [MEDIA_LABEL "Disc image"] [MEDIA_EXTENSIONS iso bin chd] [MULTI_MEDIA]
#     [LOGO_PNG <png>] [GAME_ICON_PNG <png>] [INSTALLER_ICON_PNG <png>]
#     [GENERATED_APK_NAME DutyFree2000.apk] [SIGNING_NAME "..."] [ISSUE_URL <url>] [SUPPORT_URL <url>]
#     INSTALLER_NATIVE_LIBRARY dfinstaller  INSTALLER_NATIVE_LIBS [<abi>=]<libdfinstaller.so> ...
#     GAME_ACTIVITY NATIVE|SDL  GAME_NATIVE_LIBS [<abi>=]<libgame.so> ...
#     [GAME_NATIVE_LIBRARY dutyfree2000]        # required for NATIVE, the android.app.lib_name
#     [SDL_JAVA_DIR <SDL3>/android-project/app/src/main/java]   # required for SDL
#     [CAPTURE_STDERR_LOG] [UNPACK_ASSET_DIR edition] [UNPACK_MARKER_FILE disc.bin]
#     [GAME_ASSET_DIRS <prefix>=<dir> ...] [INSTALLER_ASSETS <name>=<file> ...]
#     [GAME_FEATURES_XML "<uses-feature .../>"]
#     [KEYSTORE <file> (KEYSTORE_PASSWORD_ENV <VAR> | KEYSTORE_PASSWORD_FILE <file>)
#       [KEY_ALIAS <alias>] [KEY_PASSWORD_ENV <VAR> | KEY_PASSWORD_FILE <file>]]
#     [GENERATED_KEY]                           # throwaway key, for tests
#     [ABI arm64-v8a] [MIN_SDK 26] [TARGET_SDK 35]
#     [ANDROID_SDK <dir>] [BUILD_TOOLS <dir>] [ANDROID_JAR <file>])
#
# A build target can run it as a script too, with the same arguments in SHIMMY_APK_ARGS:
#   cmake "-DSHIMMY_APK_ARGS=WORK_DIR;...;GAME_ACTIVITY;NATIVE" -P <shimmy>/cmake/ShimmyAndroidApk.cmake

if(CMAKE_SCRIPT_MODE_FILE STREQUAL CMAKE_CURRENT_LIST_FILE)
    cmake_minimum_required(VERSION 3.18)
elseif(CMAKE_VERSION VERSION_LESS 3.18)
    message(FATAL_ERROR "cmake/ShimmyAndroidApk.cmake needs CMake 3.18 or newer")
endif()

set(SHIMMY_ANDROID_APK_DIR "${CMAKE_CURRENT_LIST_DIR}/..")
get_filename_component(SHIMMY_ANDROID_APK_DIR "${SHIMMY_ANDROID_APK_DIR}" ABSOLUTE)

function(_shimmy_apk_run)
    execute_process(COMMAND ${ARGN} RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(NOT rc EQUAL 0)
        string(REPLACE ";" " " cmd "${ARGN}")
        message(FATAL_ERROR "Shimmy APK step failed (${rc}): ${cmd}\n${out}${err}")
    endif()
    if(out)
        string(STRIP "${out}" out)
        message(STATUS "${out}")
    endif()
endfunction()

# Escapes a value for a .properties file read as UTF-8.
function(_shimmy_apk_prop_escape out value)
    string(REPLACE "\\" "\\\\" value "${value}")
    string(REPLACE "\n" "\\n" value "${value}")
    string(REPLACE "\r" "\\r" value "${value}")
    string(REGEX REPLACE "^ " "\\\\ " value "${value}")
    set(${out} "${value}" PARENT_SCOPE)
endfunction()

function(_shimmy_apk_write_props file)
    set(text "# Written by cmake/ShimmyAndroidApk.cmake\n")
    # Quoted, so empty values keep their place in the key value list.
    set(args "${ARGN}")
    list(LENGTH args n)
    set(i 0)
    while(i LESS n)
        list(GET args ${i} key)
        math(EXPR j "${i} + 1")
        list(GET args ${j} value)
        if(NOT value STREQUAL "")
            _shimmy_apk_prop_escape(value "${value}")
            string(APPEND text "${key}=${value}\n")
        endif()
        math(EXPR i "${i} + 2")
    endwhile()
    file(WRITE "${file}" "${text}")
endfunction()

function(_shimmy_apk_require prefix)
    foreach(name IN LISTS ARGN)
        if("${${prefix}_${name}}" STREQUAL "")
            message(FATAL_ERROR "shimmy_android_apk: ${name} is required")
        endif()
    endforeach()
endfunction()

# Finds the newest entry of a glob by natural version order.
function(_shimmy_apk_newest out pattern)
    file(GLOB found LIST_DIRECTORIES true "${pattern}")
    if(NOT found)
        set(${out} "" PARENT_SCOPE)
        return()
    endif()
    list(SORT found COMPARE NATURAL ORDER DESCENDING)
    list(GET found 0 newest)
    set(${out} "${newest}" PARENT_SCOPE)
endfunction()

function(_shimmy_apk_tools prefix)
    set(sdk "${${prefix}_ANDROID_SDK}")
    if(sdk STREQUAL "")
        if(DEFINED ENV{ANDROID_HOME} AND NOT "$ENV{ANDROID_HOME}" STREQUAL "")
            set(sdk "$ENV{ANDROID_HOME}")
        elseif(DEFINED ENV{ANDROID_SDK_ROOT} AND NOT "$ENV{ANDROID_SDK_ROOT}" STREQUAL "")
            set(sdk "$ENV{ANDROID_SDK_ROOT}")
        endif()
    endif()
    set(build_tools "${${prefix}_BUILD_TOOLS}")
    if(build_tools STREQUAL "")
        if(sdk STREQUAL "")
            message(FATAL_ERROR "shimmy_android_apk: set ANDROID_SDK, BUILD_TOOLS or ANDROID_HOME")
        endif()
        _shimmy_apk_newest(build_tools "${sdk}/build-tools/*")
    endif()
    set(android_jar "${${prefix}_ANDROID_JAR}")
    if(android_jar STREQUAL "")
        set(android_jar "${sdk}/platforms/android-${${prefix}_TARGET_SDK}/android.jar")
    endif()
    if(CMAKE_HOST_WIN32)
        set(exe ".exe")
    else()
        set(exe "")
    endif()
    set(aapt2 "${build_tools}/aapt2${exe}")
    set(d8_jar "${build_tools}/lib/d8.jar")
    foreach(f aapt2 d8_jar android_jar)
        if(NOT EXISTS "${${f}}")
            message(FATAL_ERROR "shimmy_android_apk: missing ${${f}}. Install the Android SDK build-tools and"
                " platform android-${${prefix}_TARGET_SDK}.")
        endif()
    endforeach()
    set(java_hints "")
    if(DEFINED ENV{JAVA_HOME} AND NOT "$ENV{JAVA_HOME}" STREQUAL "")
        list(APPEND java_hints "$ENV{JAVA_HOME}/bin")
    endif()
    find_program(SHIMMY_APK_JAVAC javac HINTS ${java_hints})
    find_program(SHIMMY_APK_JAVA java HINTS ${java_hints})
    if(NOT SHIMMY_APK_JAVAC OR NOT SHIMMY_APK_JAVA)
        message(FATAL_ERROR "shimmy_android_apk: javac and java 11 or newer are required")
    endif()
    set(${prefix}_AAPT2 "${aapt2}" PARENT_SCOPE)
    set(${prefix}_D8_JAR "${d8_jar}" PARENT_SCOPE)
    set(${prefix}_JAR "${android_jar}" PARENT_SCOPE)
    set(${prefix}_JAVAC "${SHIMMY_APK_JAVAC}" PARENT_SCOPE)
    set(${prefix}_JAVA "${SHIMMY_APK_JAVA}" PARENT_SCOPE)
endfunction()

# Compiles Java sources against android.jar and dexes them into <out_dir>/classes.dex.
function(_shimmy_apk_dex java javac d8_jar android_jar min_sdk out_dir)
    set(sources ${ARGN})
    file(REMOVE_RECURSE "${out_dir}/classes" "${out_dir}/dex")
    file(MAKE_DIRECTORY "${out_dir}/classes" "${out_dir}/dex")
    _shimmy_apk_run("${javac}" --release 11 -nowarn -encoding UTF-8 -classpath "${android_jar}"
        -d "${out_dir}/classes" ${sources})
    file(GLOB_RECURSE classes "${out_dir}/classes/*.class")
    _shimmy_apk_run("${java}" -cp "${d8_jar}" com.android.tools.r8.D8 --release --min-api ${min_sdk}
        --lib "${android_jar}" --output "${out_dir}/dex" ${classes})
    if(NOT EXISTS "${out_dir}/dex/classes.dex")
        message(FATAL_ERROR "shimmy_android_apk: d8 wrote no classes.dex into ${out_dir}/dex")
    endif()
endfunction()

# Compiles and links one APK's resources and manifest into <dir>/base.apk.
function(_shimmy_apk_link aapt2 android_jar manifest res_dir dir min_sdk target_sdk)
    set(inputs "")
    file(GLOB_RECURSE res_files "${res_dir}/*")
    if(res_files)
        _shimmy_apk_run("${aapt2}" compile --dir "${res_dir}" -o "${dir}/res.zip")
        set(inputs "${dir}/res.zip")
    endif()
    _shimmy_apk_run("${aapt2}" link -I "${android_jar}" --manifest "${manifest}"
        --min-sdk-version ${min_sdk} --target-sdk-version ${target_sdk}
        -o "${dir}/base.apk" ${inputs})
endfunction()

function(shimmy_android_apk)
    set(options MULTI_MEDIA CAPTURE_STDERR_LOG GENERATED_KEY)
    set(one WORK_DIR OUTPUT GAME_TEMPLATE_OUTPUT VERSION_NAME VERSION_CODE GAME_ID TITLE
        INSTALLER_PACKAGE_ID GAME_PACKAGE_ID ACCENT_RGB MEDIA_LABEL LOGO_PNG GAME_ICON_PNG
        INSTALLER_ICON_PNG GENERATED_APK_NAME SIGNING_NAME ISSUE_URL SUPPORT_URL
        INSTALLER_NATIVE_LIBRARY GAME_ACTIVITY GAME_NATIVE_LIBRARY SDL_JAVA_DIR UNPACK_ASSET_DIR
        UNPACK_MARKER_FILE GAME_FEATURES_XML KEYSTORE KEYSTORE_PASSWORD_ENV KEYSTORE_PASSWORD_FILE
        KEY_ALIAS KEY_PASSWORD_ENV KEY_PASSWORD_FILE
        ABI MIN_SDK TARGET_SDK ANDROID_SDK BUILD_TOOLS ANDROID_JAR INSTALLER_ACTIVITY UNINSTALL_ACTIVITY)
    set(multi MEDIA_EXTENSIONS INSTALLER_NATIVE_LIBS GAME_NATIVE_LIBS GAME_ASSET_DIRS INSTALLER_ASSETS)
    cmake_parse_arguments(A "${options}" "${one}" "${multi}" ${ARGN})
    if(A_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "shimmy_android_apk: unknown arguments ${A_UNPARSED_ARGUMENTS}")
    endif()
    _shimmy_apk_require(A WORK_DIR OUTPUT VERSION_NAME VERSION_CODE GAME_ID TITLE INSTALLER_PACKAGE_ID
        GAME_PACKAGE_ID INSTALLER_NATIVE_LIBRARY INSTALLER_NATIVE_LIBS GAME_ACTIVITY GAME_NATIVE_LIBS)
    foreach(pair "ABI;arm64-v8a" "MIN_SDK;26" "TARGET_SDK;35" "ACCENT_RGB;0x2563EB"
                 "INSTALLER_ACTIVITY;io.shimmy.installer.ShimmyInstallerActivity"
                 "UNINSTALL_ACTIVITY;io.shimmy.installer.ShimmyUninstallActivity")
        list(GET pair 0 k)
        list(GET pair 1 v)
        if("${A_${k}}" STREQUAL "")
            set(A_${k} "${v}")
        endif()
    endforeach()
    if(NOT A_VERSION_CODE MATCHES "^[0-9]+$")
        message(FATAL_ERROR "shimmy_android_apk: VERSION_CODE must be an integer, not ${A_VERSION_CODE}")
    endif()
    if(A_INSTALLER_PACKAGE_ID STREQUAL A_GAME_PACKAGE_ID)
        message(FATAL_ERROR "shimmy_android_apk: INSTALLER_PACKAGE_ID and GAME_PACKAGE_ID must differ")
    endif()
    if(A_GAME_ACTIVITY STREQUAL "NATIVE")
        _shimmy_apk_require(A GAME_NATIVE_LIBRARY)
        set(game_activity "io.shimmy.installer.ShimmyNativeGameActivity")
        set(game_meta "<meta-data android:name=\"android.app.lib_name\" android:value=\"${A_GAME_NATIVE_LIBRARY}\" />")
    elseif(A_GAME_ACTIVITY STREQUAL "SDL")
        _shimmy_apk_require(A SDL_JAVA_DIR)
        set(game_activity "io.shimmy.installer.ShimmySdlGameActivity")
        set(game_meta "")
    else()
        message(FATAL_ERROR "shimmy_android_apk: GAME_ACTIVITY is NATIVE or SDL, not ${A_GAME_ACTIVITY}")
    endif()
    if(A_KEYSTORE AND A_GENERATED_KEY)
        message(FATAL_ERROR "shimmy_android_apk: use KEYSTORE or GENERATED_KEY, not both")
    endif()
    if(NOT A_KEYSTORE AND NOT A_GENERATED_KEY)
        message(FATAL_ERROR "shimmy_android_apk: set KEYSTORE with KEYSTORE_PASSWORD_ENV, or GENERATED_KEY")
    endif()
    if(A_KEYSTORE)
        if(NOT A_KEYSTORE_PASSWORD_ENV AND NOT A_KEYSTORE_PASSWORD_FILE)
            message(FATAL_ERROR "shimmy_android_apk: KEYSTORE needs KEYSTORE_PASSWORD_ENV or KEYSTORE_PASSWORD_FILE")
        endif()
    endif()
    if(A_UNPACK_MARKER_FILE AND NOT A_UNPACK_ASSET_DIR)
        message(FATAL_ERROR "shimmy_android_apk: UNPACK_MARKER_FILE needs UNPACK_ASSET_DIR")
    endif()

    _shimmy_apk_tools(A)
    set(shimmy "${SHIMMY_ANDROID_APK_DIR}")
    set(work "${A_WORK_DIR}")
    set(host "${work}/host")
    set(gdir "${work}/game")
    set(idir "${work}/installer")
    file(REMOVE_RECURSE "${host}" "${gdir}" "${idir}")
    file(MAKE_DIRECTORY "${host}" "${gdir}/res" "${gdir}/assets" "${idir}/res" "${idir}/assets")

    # Host APK tool: the same zip builder and signer the installer runs on the device.
    set(jsrc "${shimmy}/android/java/io/shimmy/installer")
    _shimmy_apk_run("${A_JAVAC}" --release 11 -nowarn -d "${host}"
        "${jsrc}/ShimmyApkZipBuilder.java" "${jsrc}/ShimmyApkV2Signer.java"
        "${jsrc}/ShimmyLocalSigningKey.java" "${shimmy}/android/tools/ShimmyApkPack.java")
    set(pack "${A_JAVA}" -cp "${host}" io.shimmy.installer.ShimmyApkPack)

    # Declarative configs.
    string(REPLACE ";" "," extensions "${A_MEDIA_EXTENSIONS}")
    if(A_MULTI_MEDIA)
        set(multi_media true)
    else()
        set(multi_media false)
    endif()
    if(A_CAPTURE_STDERR_LOG)
        set(capture true)
    else()
        set(capture false)
    endif()
    set(logo_asset "")
    if(A_LOGO_PNG)
        get_filename_component(logo_asset "${A_LOGO_PNG}" NAME)
    endif()
    set(game_icon_asset "")
    if(A_GAME_ICON_PNG)
        set(game_icon_asset "shimmy-game-icon.png")
    endif()
    _shimmy_apk_write_props("${idir}/assets/shimmy-installer.properties"
        gameId "${A_GAME_ID}" title "${A_TITLE}"
        installerPackageId "${A_INSTALLER_PACKAGE_ID}" gamePackageId "${A_GAME_PACKAGE_ID}"
        accentRgb "${A_ACCENT_RGB}" mediaLabel "${A_MEDIA_LABEL}" mediaExtensions "${extensions}"
        multiMedia "${multi_media}" logoAsset "${logo_asset}" gameIconAsset "${game_icon_asset}"
        templateApkAsset "game-template.apk" generatedApkName "${A_GENERATED_APK_NAME}"
        signingName "${A_SIGNING_NAME}" nativeLibrary "${A_INSTALLER_NATIVE_LIBRARY}"
        issueUrl "${A_ISSUE_URL}" supportUrl "${A_SUPPORT_URL}")
    _shimmy_apk_write_props("${gdir}/assets/shimmy-game.properties"
        gameId "${A_GAME_ID}" title "${A_TITLE}" accentRgb "${A_ACCENT_RGB}" issueUrl "${A_ISSUE_URL}"
        captureStderrLog "${capture}" unpackAssetDir "${A_UNPACK_ASSET_DIR}"
        unpackMarkerFile "${A_UNPACK_MARKER_FILE}" targetActivityClass "${game_activity}")

    # Manifests.
    set(SHIMMY_INSTALLER_PACKAGE_ID "${A_INSTALLER_PACKAGE_ID}")
    set(SHIMMY_GAME_PACKAGE_ID "${A_GAME_PACKAGE_ID}")
    string(REPLACE "&" "&amp;" SHIMMY_TITLE "${A_TITLE}")
    string(REPLACE "<" "&lt;" SHIMMY_TITLE "${SHIMMY_TITLE}")
    string(REPLACE "\"" "&quot;" SHIMMY_TITLE "${SHIMMY_TITLE}")
    string(REPLACE "'" "\\'" SHIMMY_TITLE "${SHIMMY_TITLE}")
    set(SHIMMY_VERSION_CODE "${A_VERSION_CODE}")
    set(SHIMMY_VERSION_NAME "${A_VERSION_NAME}")
    set(SHIMMY_MIN_SDK "${A_MIN_SDK}")
    set(SHIMMY_TARGET_SDK "${A_TARGET_SDK}")
    set(SHIMMY_INSTALLER_ACTIVITY "${A_INSTALLER_ACTIVITY}")
    set(SHIMMY_UNINSTALL_ACTIVITY "${A_UNINSTALL_ACTIVITY}")
    set(SHIMMY_CRASH_PROCESS_BLOCK "")
    set(SHIMMY_GAME_ACTIVITY "${game_activity}")
    set(SHIMMY_GAME_ACTIVITY_META "${game_meta}")
    set(SHIMMY_GAME_FEATURES "${A_GAME_FEATURES_XML}")
    set(icon_attr "android:icon=\"@mipmap/ic_launcher\"")
    set(SHIMMY_ICON_ATTRIBUTE "")
    if(A_INSTALLER_ICON_PNG)
        set(SHIMMY_ICON_ATTRIBUTE "${icon_attr}")
        configure_file("${A_INSTALLER_ICON_PNG}" "${idir}/res/mipmap-xxxhdpi/ic_launcher.png" COPYONLY)
    endif()
    configure_file("${shimmy}/android/templates/AndroidManifest.installer.xml.in"
        "${idir}/AndroidManifest.xml" @ONLY)
    set(SHIMMY_ICON_ATTRIBUTE "")
    if(A_GAME_ICON_PNG)
        set(SHIMMY_ICON_ATTRIBUTE "${icon_attr}")
        configure_file("${A_GAME_ICON_PNG}" "${gdir}/res/mipmap-xxxhdpi/ic_launcher.png" COPYONLY)
        configure_file("${A_GAME_ICON_PNG}" "${idir}/assets/${game_icon_asset}" COPYONLY)
    endif()
    configure_file("${shimmy}/android/templates/AndroidManifest.game.xml.in"
        "${gdir}/AndroidManifest.xml" @ONLY)
    foreach(mode values values-night)
        configure_file("${shimmy}/android/res/${mode}/styles.xml" "${idir}/res/${mode}/styles.xml" COPYONLY)
    endforeach()
    if(A_LOGO_PNG)
        configure_file("${A_LOGO_PNG}" "${idir}/assets/${logo_asset}" COPYONLY)
    endif()

    # DEX: every Shimmy Activity for both APKs, plus SDL3's Java and the SDL Activity for SDL games.
    file(GLOB shimmy_java "${jsrc}/*.java")
    _shimmy_apk_dex("${A_JAVA}" "${A_JAVAC}" "${A_D8_JAR}" "${A_JAR}" ${A_MIN_SDK} "${idir}" ${shimmy_java})
    set(game_java ${shimmy_java})
    if(A_GAME_ACTIVITY STREQUAL "SDL")
        file(GLOB_RECURSE sdl_java "${A_SDL_JAVA_DIR}/*.java")
        if(NOT sdl_java)
            message(FATAL_ERROR "shimmy_android_apk: SDL_JAVA_DIR holds no Java: ${A_SDL_JAVA_DIR}")
        endif()
        file(GLOB shimmy_sdl_java "${shimmy}/android/sdl/io/shimmy/installer/*.java")
        list(APPEND game_java ${shimmy_sdl_java} ${sdl_java})
    endif()
    _shimmy_apk_dex("${A_JAVA}" "${A_JAVAC}" "${A_D8_JAR}" "${A_JAR}" ${A_MIN_SDK} "${gdir}" ${game_java})

    # Game template APK, unsigned: the installer signs the game with the player's local key.
    _shimmy_apk_link("${A_AAPT2}" "${A_JAR}" "${gdir}/AndroidManifest.xml" "${gdir}/res" "${gdir}"
        ${A_MIN_SDK} ${A_TARGET_SDK})
    set(game_args --base "${gdir}/base.apk" --out "${gdir}/game-template.apk" --dex "${gdir}/dex/classes.dex"
        --asset "shimmy-game.properties=${gdir}/assets/shimmy-game.properties")
    set(game_entries --entry classes.dex --entry assets/shimmy-game.properties)
    set(game_abis "")
    foreach(lib IN LISTS A_GAME_NATIVE_LIBS)
        if(lib MATCHES "^([A-Za-z0-9_-]+)=(.+)$")
            set(lib_abi "${CMAKE_MATCH_1}")
            set(lib_path "${CMAKE_MATCH_2}")
        else()
            set(lib_abi "${A_ABI}")
            set(lib_path "${lib}")
        endif()
        get_filename_component(name "${lib_path}" NAME)
        list(APPEND game_args --lib "${lib_abi}=${lib_path}")
        list(APPEND game_entries --entry "lib/${lib_abi}/${name}")
        list(APPEND game_abis "${lib_abi}")
    endforeach()
    list(REMOVE_DUPLICATES game_abis)
    if(A_GAME_ACTIVITY STREQUAL "NATIVE")
        foreach(abi IN LISTS game_abis)
            list(APPEND game_entries --entry "lib/${abi}/lib${A_GAME_NATIVE_LIBRARY}.so")
        endforeach()
    endif()
    foreach(dir IN LISTS A_GAME_ASSET_DIRS)
        list(APPEND game_args --asset-dir "${dir}")
    endforeach()
    _shimmy_apk_run(${pack} assemble ${game_args})
    _shimmy_apk_run(${pack} verify --apk "${gdir}/game-template.apk" ${game_entries})

    # Installer APK, signed.
    _shimmy_apk_link("${A_AAPT2}" "${A_JAR}" "${idir}/AndroidManifest.xml" "${idir}/res" "${idir}"
        ${A_MIN_SDK} ${A_TARGET_SDK})
    set(inst_args --base "${idir}/base.apk" --out "${idir}/unsigned.apk" --dex "${idir}/dex/classes.dex"
        --asset "game-template.apk=${gdir}/game-template.apk"
        --asset "shimmy-installer.properties=${idir}/assets/shimmy-installer.properties")
    set(inst_entries --entry classes.dex --entry assets/game-template.apk
        --entry assets/shimmy-installer.properties)
    # The Ko-fi support badge the Finish and uninstall screens show, rasterized from its SVG.
    list(APPEND inst_args --asset "shimmy-kofi-badge.png=${shimmy}/assets/kofi-badge-4x.png")
    list(APPEND inst_entries --entry assets/shimmy-kofi-badge.png)
    if(A_LOGO_PNG)
        list(APPEND inst_args --asset "${logo_asset}=${idir}/assets/${logo_asset}")
        list(APPEND inst_entries --entry "assets/${logo_asset}")
    endif()
    if(A_GAME_ICON_PNG)
        list(APPEND inst_args --asset "${game_icon_asset}=${idir}/assets/${game_icon_asset}")
        list(APPEND inst_entries --entry "assets/${game_icon_asset}")
    endif()
    foreach(asset IN LISTS A_INSTALLER_ASSETS)
        list(APPEND inst_args --asset "${asset}")
    endforeach()
    set(inst_abis "")
    foreach(lib IN LISTS A_INSTALLER_NATIVE_LIBS)
        if(lib MATCHES "^([A-Za-z0-9_-]+)=(.+)$")
            set(lib_abi "${CMAKE_MATCH_1}")
            set(lib_path "${CMAKE_MATCH_2}")
        else()
            set(lib_abi "${A_ABI}")
            set(lib_path "${lib}")
        endif()
        list(APPEND inst_args --lib "${lib_abi}=${lib_path}")
        list(APPEND inst_abis "${lib_abi}")
    endforeach()
    list(REMOVE_DUPLICATES inst_abis)
    foreach(abi IN LISTS inst_abis)
        list(APPEND inst_entries --entry "lib/${abi}/lib${A_INSTALLER_NATIVE_LIBRARY}.so")
    endforeach()
    _shimmy_apk_run(${pack} assemble ${inst_args})
    if(A_GENERATED_KEY)
        set(sign_args --generate-key "${A_TITLE} Test")
    else()
        set(sign_args --keystore "${A_KEYSTORE}")
        if(A_KEYSTORE_PASSWORD_FILE)
            list(APPEND sign_args --storepass-file "${A_KEYSTORE_PASSWORD_FILE}")
        else()
            list(APPEND sign_args --storepass-env "${A_KEYSTORE_PASSWORD_ENV}")
        endif()
        if(A_KEY_ALIAS)
            list(APPEND sign_args --alias "${A_KEY_ALIAS}")
        endif()
        if(A_KEY_PASSWORD_FILE)
            list(APPEND sign_args --keypass-file "${A_KEY_PASSWORD_FILE}")
        elseif(A_KEY_PASSWORD_ENV)
            list(APPEND sign_args --keypass-env "${A_KEY_PASSWORD_ENV}")
        endif()
    endif()
    get_filename_component(out_dir "${A_OUTPUT}" DIRECTORY)
    if(out_dir)
        file(MAKE_DIRECTORY "${out_dir}")
    endif()
    _shimmy_apk_run(${pack} sign --in "${idir}/unsigned.apk" --out "${A_OUTPUT}" ${sign_args})
    _shimmy_apk_run(${pack} verify --apk "${A_OUTPUT}" --signed ${inst_entries})
    file(REMOVE "${idir}/unsigned.apk")
    if(A_GAME_TEMPLATE_OUTPUT)
        configure_file("${gdir}/game-template.apk" "${A_GAME_TEMPLATE_OUTPUT}" COPYONLY)
    endif()
endfunction()

if(CMAKE_SCRIPT_MODE_FILE STREQUAL CMAKE_CURRENT_LIST_FILE)
    if(NOT DEFINED SHIMMY_APK_ARGS)
        message(FATAL_ERROR "Pass the shimmy_android_apk arguments as -DSHIMMY_APK_ARGS=<list>")
    endif()
    shimmy_android_apk(${SHIMMY_APK_ARGS})
endif()
