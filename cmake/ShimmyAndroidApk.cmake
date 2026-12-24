# SPDX-License-Identifier: MIT
#
# Declarative Android packaging for Shimmy ports. A port names its facts and native libraries and
# this file builds the one APK the port ships: it writes assets/shimmy-game.properties, renders the
# manifest, compiles Shimmy's Java (and SDL3's, for an SDL game) to DEX with javac and d8, compiles
# and links resources with aapt2, assembles the APK with the extractor and game native libraries,
# signs it with apksigner and verifies it. The APK needs no installer, installs nothing and asks
# for no permission. Its first start runs the setup that extracts the player's media into app
# private storage. The port repository carries no Java, no Python and no shell script.
#
# Every step runs with execute_process, so call it from a cmake -P packaging script:
#
#   include(<shimmy>/cmake/ShimmyAndroidApk.cmake)
#   shimmy_android_apk(
#     WORK_DIR <dir>  OUTPUT <game.apk>
#     VERSION_NAME 1.2.0  VERSION_CODE 12
#     GAME_ID dutyfree2000  TITLE DutyFree2000  PACKAGE_ID org.dutyfree2000
#     [ACCENT_RGB 0x2563EB] [MEDIA_LABEL "Disc image"] [MEDIA_EXTENSIONS iso bin chd] [MULTI_MEDIA]
#     [LOGO_PNG <png>] [ICON_PNG <png>] [ISSUE_URL <url>] [SUPPORT_URL <url>]
#     EXTRACTOR_LIBRARY dfextract  [EXTRACTOR_NATIVE_LIBS [<abi>=]<libdfextract.so> ...]
#     GAME_ACTIVITY NATIVE|SDL  GAME_NATIVE_LIBS [<abi>=]<libgame.so> ...
#     [GAME_NATIVE_LIBRARY dutyfree2000]        # required for NATIVE, the android.app.lib_name
#     [SDL_JAVA_DIR <SDL3>/android-project/app/src/main/java]   # required for SDL
#     [DATA_DIR game] [DATA_MARKER_FILE disc.bin] [PACK_SCHEMA_VERSION 1] [CAPTURE_STDERR_LOG]
#     [GAME_ASSET_DIRS <prefix>=<dir> ...] [GAME_ASSETS <name>=<file> ...]
#     [GAME_FEATURES_XML "<uses-feature .../>"]
#     (KEYSTORE <file> (KEYSTORE_PASSWORD_ENV <VAR> | KEYSTORE_PASSWORD_FILE <file>)
#        [KEY_ALIAS <alias>] [KEY_PASSWORD_ENV <VAR> | KEY_PASSWORD_FILE <file>]
#      | TEST_KEY)                              # TEST_KEY signs with a throwaway key, for tests
#     [ABI arm64-v8a] [MIN_SDK 26] [TARGET_SDK 35]
#     [ANDROID_SDK <dir>] [BUILD_TOOLS <dir>] [ANDROID_JAR <file>]
#     [STRIP_TOOL <llvm-strip>] [ALLOW_UNSTRIPPED] [COMPRESS_NATIVE_LIBS])
#
# Every ELF native library is stripped with llvm-strip --strip-unneeded into the work folder before
# it joins the APK, and the packer refuses an APK that still holds a symbol table. STRIP_TOOL names
# the tool. Without it the NDK is searched (ANDROID_NDK_HOME, ANDROID_NDK_ROOT, ANDROID_NDK, then
# <sdk>/ndk/<newest>) and then PATH. An ELF library with no strip tool is a configure error unless
# ALLOW_UNSTRIPPED is given. Files that are not ELF, such as test stand ins, pass untouched.
#
# Native library storage has two modes. The default stores each library uncompressed and 16 KiB
# aligned and writes android:extractNativeLibs="false": the system maps it from the APK, nothing is
# copied at install, and the APK is as large as the libraries. COMPRESS_NATIVE_LIBS deflates each
# library at level 9 and writes extractNativeLibs="true": the APK shrinks by the compression ratio of
# the libraries (a stripped game library is usually 55 to 70 percent smaller) and the package
# manager extracts one copy per library into app storage at install, so the installed size is the
# uncompressed libraries plus the APK. The 16 KiB ELF segment alignment (p_align) is a property of
# the linked library and holds in both modes, so a 16 KiB page device runs either.
#
# EXTRACTOR_LIBRARY names the library that defines SHIMMY_ANDROID_EXTRACTOR from
# include/shimmy/android_jni.h. It ships from EXTRACTOR_NATIVE_LIBS, or from GAME_NATIVE_LIBS when
# the game library carries the extractor itself. The setup extracts into filesDir/<DATA_DIR> and
# the game reads its data there. DATA_MARKER_FILE names a file the extraction must leave in it.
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

# Answers the SDK folder: the argument, ANDROID_HOME, then ANDROID_SDK_ROOT, or an empty string.
function(_shimmy_apk_sdk prefix out)
    set(sdk "${${prefix}_ANDROID_SDK}")
    foreach(var ANDROID_HOME ANDROID_SDK_ROOT)
        if(sdk STREQUAL "")
            set(sdk "$ENV{${var}}")
        endif()
    endforeach()
    set(${out} "${sdk}" PARENT_SCOPE)
endfunction()

function(_shimmy_apk_tools prefix)
    _shimmy_apk_sdk(${prefix} sdk)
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
    set(apksigner_jar "${build_tools}/lib/apksigner.jar")
    foreach(f aapt2 d8_jar apksigner_jar android_jar)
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
    set(${prefix}_APKSIGNER_JAR "${apksigner_jar}" PARENT_SCOPE)
    set(${prefix}_JAR "${android_jar}" PARENT_SCOPE)
    set(${prefix}_JAVAC "${SHIMMY_APK_JAVAC}" PARENT_SCOPE)
    set(${prefix}_JAVA "${SHIMMY_APK_JAVA}" PARENT_SCOPE)
endfunction()

# Splits [<abi>=]<path> into the ABI and the path.
function(_shimmy_apk_lib_split spec default_abi out_abi out_path)
    if(spec MATCHES "^([A-Za-z0-9_-]+)=(.+)$")
        set(${out_abi} "${CMAKE_MATCH_1}" PARENT_SCOPE)
        set(${out_path} "${CMAKE_MATCH_2}" PARENT_SCOPE)
    else()
        set(${out_abi} "${default_abi}" PARENT_SCOPE)
        set(${out_path} "${spec}" PARENT_SCOPE)
    endif()
endfunction()

function(_shimmy_apk_is_elf out file)
    file(READ "${file}" magic LIMIT 4 HEX)
    if(magic STREQUAL "7f454c46")
        set(${out} TRUE PARENT_SCOPE)
    else()
        set(${out} FALSE PARENT_SCOPE)
    endif()
endfunction()

# Finds llvm-strip: the named tool, the NDK, then PATH. Answers an empty string when there is none.
function(_shimmy_apk_find_strip prefix out)
    if(NOT "${${prefix}_STRIP_TOOL}" STREQUAL "")
        if(NOT EXISTS "${${prefix}_STRIP_TOOL}")
            message(FATAL_ERROR "shimmy_android_apk: STRIP_TOOL does not exist: ${${prefix}_STRIP_TOOL}")
        endif()
        set(${out} "${${prefix}_STRIP_TOOL}" PARENT_SCOPE)
        return()
    endif()
    if(CMAKE_HOST_WIN32)
        set(exe ".exe")
    else()
        set(exe "")
    endif()
    set(roots "")
    foreach(var ANDROID_NDK_HOME ANDROID_NDK_ROOT ANDROID_NDK)
        if(DEFINED ENV{${var}} AND NOT "$ENV{${var}}" STREQUAL "")
            list(APPEND roots "$ENV{${var}}")
        endif()
    endforeach()
    _shimmy_apk_sdk(${prefix} sdk)
    if(NOT sdk STREQUAL "")
        _shimmy_apk_newest(ndk "${sdk}/ndk/*")
        if(ndk)
            list(APPEND roots "${ndk}")
        endif()
    endif()
    foreach(root IN LISTS roots)
        file(GLOB found "${root}/toolchains/llvm/prebuilt/*/bin/llvm-strip${exe}")
        if(found)
            list(GET found 0 tool)
            set(${out} "${tool}" PARENT_SCOPE)
            return()
        endif()
    endforeach()
    find_program(SHIMMY_APK_LLVM_STRIP NAMES llvm-strip llvm-strip-23 llvm-strip-22 llvm-strip-21 llvm-strip-20
        llvm-strip-19 llvm-strip-18 llvm-strip-17)
    if(SHIMMY_APK_LLVM_STRIP)
        set(${out} "${SHIMMY_APK_LLVM_STRIP}" PARENT_SCOPE)
    else()
        set(${out} "" PARENT_SCOPE)
    endif()
endfunction()

# Copies an ELF library into outdir stripped, and answers the path the APK should take. Other files
# answer their own path.
function(_shimmy_apk_strip_lib prefix src outdir out)
    _shimmy_apk_is_elf(is_elf "${src}")
    if(NOT is_elf)
        set(${out} "${src}" PARENT_SCOPE)
        return()
    endif()
    if("${${prefix}_STRIP}" STREQUAL "")
        if(${prefix}_ALLOW_UNSTRIPPED)
            set(${out} "${src}" PARENT_SCOPE)
            return()
        endif()
        message(FATAL_ERROR "shimmy_android_apk: no llvm-strip found for ${src}. Pass STRIP_TOOL, set"
            " ANDROID_NDK_HOME, or pass ALLOW_UNSTRIPPED to ship the library with its symbols.")
    endif()
    get_filename_component(name "${src}" NAME)
    file(MAKE_DIRECTORY "${outdir}")
    _shimmy_apk_run("${CMAKE_COMMAND}" -E copy "${src}" "${outdir}/${name}")
    _shimmy_apk_run("${${prefix}_STRIP}" --strip-unneeded "${outdir}/${name}")
    file(SIZE "${src}" before)
    file(SIZE "${outdir}/${name}" after)
    message(STATUS "Stripped ${name}: ${before} -> ${after} bytes")
    set(${out} "${outdir}/${name}" PARENT_SCOPE)
endfunction()

function(shimmy_android_apk)
    set(options MULTI_MEDIA CAPTURE_STDERR_LOG TEST_KEY ALLOW_UNSTRIPPED COMPRESS_NATIVE_LIBS)
    set(one STRIP_TOOL WORK_DIR OUTPUT VERSION_NAME VERSION_CODE GAME_ID TITLE PACKAGE_ID ACCENT_RGB MEDIA_LABEL
        LOGO_PNG ICON_PNG ISSUE_URL SUPPORT_URL EXTRACTOR_LIBRARY GAME_ACTIVITY GAME_NATIVE_LIBRARY
        SDL_JAVA_DIR DATA_DIR DATA_MARKER_FILE PACK_SCHEMA_VERSION GAME_FEATURES_XML KEYSTORE KEYSTORE_PASSWORD_ENV
        KEYSTORE_PASSWORD_FILE KEY_ALIAS KEY_PASSWORD_ENV KEY_PASSWORD_FILE
        ABI MIN_SDK TARGET_SDK ANDROID_SDK BUILD_TOOLS ANDROID_JAR)
    set(multi MEDIA_EXTENSIONS EXTRACTOR_NATIVE_LIBS GAME_NATIVE_LIBS GAME_ASSET_DIRS GAME_ASSETS)
    cmake_parse_arguments(A "${options}" "${one}" "${multi}" ${ARGN})
    if(A_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "shimmy_android_apk: unknown arguments ${A_UNPARSED_ARGUMENTS}")
    endif()
    _shimmy_apk_require(A WORK_DIR OUTPUT VERSION_NAME VERSION_CODE GAME_ID TITLE PACKAGE_ID
        EXTRACTOR_LIBRARY GAME_ACTIVITY GAME_NATIVE_LIBS)
    foreach(pair "ABI;arm64-v8a" "MIN_SDK;26" "TARGET_SDK;35" "ACCENT_RGB;0x2563EB" "DATA_DIR;game")
        list(GET pair 0 k)
        list(GET pair 1 v)
        if("${A_${k}}" STREQUAL "")
            set(A_${k} "${v}")
        endif()
    endforeach()
    if(NOT A_VERSION_CODE MATCHES "^[0-9]+$")
        message(FATAL_ERROR "shimmy_android_apk: VERSION_CODE must be an integer, not ${A_VERSION_CODE}")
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
    if(A_KEYSTORE AND A_TEST_KEY)
        message(FATAL_ERROR "shimmy_android_apk: use KEYSTORE or TEST_KEY, not both")
    endif()
    if(NOT A_KEYSTORE AND NOT A_TEST_KEY)
        message(FATAL_ERROR "shimmy_android_apk: set KEYSTORE with KEYSTORE_PASSWORD_ENV, or TEST_KEY")
    endif()
    if(A_KEYSTORE AND NOT A_KEYSTORE_PASSWORD_ENV AND NOT A_KEYSTORE_PASSWORD_FILE)
        message(FATAL_ERROR "shimmy_android_apk: KEYSTORE needs KEYSTORE_PASSWORD_ENV or KEYSTORE_PASSWORD_FILE")
    endif()
    foreach(secret KEYSTORE_PASSWORD KEY_PASSWORD)
        if(A_${secret}_ENV AND A_${secret}_FILE)
            message(FATAL_ERROR "shimmy_android_apk: use ${secret}_ENV or ${secret}_FILE, not both")
        endif()
    endforeach()

    _shimmy_apk_tools(A)
    _shimmy_apk_find_strip(A A_STRIP)
    if(A_COMPRESS_NATIVE_LIBS)
        set(SHIMMY_EXTRACT_NATIVE_LIBS "true")
        set(lib_mode --native-libs deflated)
    else()
        set(SHIMMY_EXTRACT_NATIVE_LIBS "false")
        set(lib_mode --native-libs stored)
    endif()
    set(verify_mode ${lib_mode})
    if(A_ALLOW_UNSTRIPPED)
        list(APPEND verify_mode --allow-unstripped yes)
    endif()
    set(shimmy "${SHIMMY_ANDROID_APK_DIR}")
    set(jsrc "${shimmy}/android/java/io/shimmy/installer")
    set(work "${A_WORK_DIR}")
    set(host "${work}/host")
    set(adir "${work}/apk")
    file(REMOVE_RECURSE "${host}" "${adir}")
    file(MAKE_DIRECTORY "${host}" "${adir}/res" "${adir}/assets")

    # Host APK assembler. It runs only on this machine and never ships in the APK.
    _shimmy_apk_run("${A_JAVAC}" --release 11 -nowarn -d "${host}" "${shimmy}/android/tools/ShimmyApkPack.java")
    set(pack "${A_JAVA}" -cp "${host}" io.shimmy.installer.ShimmyApkPack)

    # Declarative config.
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
    _shimmy_apk_write_props("${adir}/assets/shimmy-game.properties"
        gameId "${A_GAME_ID}" title "${A_TITLE}" extractorLibrary "${A_EXTRACTOR_LIBRARY}"
        accentRgb "${A_ACCENT_RGB}" issueUrl "${A_ISSUE_URL}" supportUrl "${A_SUPPORT_URL}"
        mediaLabel "${A_MEDIA_LABEL}" mediaExtensions "${extensions}" multiMedia "${multi_media}"
        logoAsset "${logo_asset}" dataDir "${A_DATA_DIR}" dataMarkerFile "${A_DATA_MARKER_FILE}"
        packSchemaVersion "${A_PACK_SCHEMA_VERSION}"
        captureStderrLog "${capture}" targetActivityClass "${game_activity}")

    # Manifest and resources.
    set(SHIMMY_PACKAGE_ID "${A_PACKAGE_ID}")
    string(REPLACE "&" "&amp;" SHIMMY_TITLE "${A_TITLE}")
    string(REPLACE "<" "&lt;" SHIMMY_TITLE "${SHIMMY_TITLE}")
    string(REPLACE "\"" "&quot;" SHIMMY_TITLE "${SHIMMY_TITLE}")
    string(REPLACE "'" "\\'" SHIMMY_TITLE "${SHIMMY_TITLE}")
    set(SHIMMY_VERSION_CODE "${A_VERSION_CODE}")
    set(SHIMMY_VERSION_NAME "${A_VERSION_NAME}")
    set(SHIMMY_MIN_SDK "${A_MIN_SDK}")
    set(SHIMMY_TARGET_SDK "${A_TARGET_SDK}")
    set(SHIMMY_GAME_ACTIVITY "${game_activity}")
    set(SHIMMY_GAME_ACTIVITY_META "${game_meta}")
    set(SHIMMY_GAME_FEATURES "${A_GAME_FEATURES_XML}")
    set(SHIMMY_ICON_ATTRIBUTE "")
    if(A_ICON_PNG)
        set(SHIMMY_ICON_ATTRIBUTE "android:icon=\"@mipmap/ic_launcher\"")
        configure_file("${A_ICON_PNG}" "${adir}/res/mipmap-xxxhdpi/ic_launcher.png" COPYONLY)
    endif()
    configure_file("${shimmy}/android/templates/AndroidManifest.game.xml.in" "${adir}/AndroidManifest.xml" @ONLY)
    foreach(mode values values-night)
        configure_file("${shimmy}/android/res/${mode}/styles.xml" "${adir}/res/${mode}/styles.xml" COPYONLY)
    endforeach()

    # DEX: every Shimmy Activity, plus SDL3's Java and the SDL Activity for SDL games.
    file(GLOB java_sources "${jsrc}/*.java")
    if(A_GAME_ACTIVITY STREQUAL "SDL")
        file(GLOB_RECURSE sdl_java "${A_SDL_JAVA_DIR}/*.java")
        if(NOT sdl_java)
            message(FATAL_ERROR "shimmy_android_apk: SDL_JAVA_DIR holds no Java: ${A_SDL_JAVA_DIR}")
        endif()
        file(GLOB shimmy_sdl_java "${shimmy}/android/sdl/io/shimmy/installer/*.java")
        list(APPEND java_sources ${shimmy_sdl_java} ${sdl_java})
    endif()
    file(MAKE_DIRECTORY "${adir}/classes" "${adir}/dex")
    _shimmy_apk_run("${A_JAVAC}" --release 11 -nowarn -encoding UTF-8 -classpath "${A_JAR}"
        -d "${adir}/classes" ${java_sources})
    file(GLOB_RECURSE classes "${adir}/classes/*.class")
    _shimmy_apk_run("${A_JAVA}" -cp "${A_D8_JAR}" com.android.tools.r8.D8 --release --min-api ${A_MIN_SDK}
        --lib "${A_JAR}" --output "${adir}/dex" ${classes})
    if(NOT EXISTS "${adir}/dex/classes.dex")
        message(FATAL_ERROR "shimmy_android_apk: d8 wrote no classes.dex into ${adir}/dex")
    endif()

    # aapt2 compiles and links the manifest and resources into the base APK.
    _shimmy_apk_run("${A_AAPT2}" compile --dir "${adir}/res" -o "${adir}/res.zip")
    _shimmy_apk_run("${A_AAPT2}" link -I "${A_JAR}" --manifest "${adir}/AndroidManifest.xml"
        --min-sdk-version ${A_MIN_SDK} --target-sdk-version ${A_TARGET_SDK}
        -o "${adir}/base.apk" "${adir}/res.zip")

    # One assembly: DEX, the extractor and game native libraries, and the assets.
    set(args --base "${adir}/base.apk" --out "${adir}/unsigned.apk" --dex "${adir}/dex/classes.dex"
        --asset "shimmy-game.properties=${adir}/assets/shimmy-game.properties"
        --asset "shimmy-kofi-badge.png=${shimmy}/assets/kofi-badge-4x.png")
    set(entries --entry classes.dex --entry assets/shimmy-game.properties --entry assets/shimmy-kofi-badge.png)
    if(A_LOGO_PNG)
        list(APPEND args --asset "${logo_asset}=${A_LOGO_PNG}")
        list(APPEND entries --entry "assets/${logo_asset}")
    endif()
    foreach(asset IN LISTS A_GAME_ASSETS)
        list(APPEND args --asset "${asset}")
    endforeach()
    foreach(dir IN LISTS A_GAME_ASSET_DIRS)
        list(APPEND args --asset-dir "${dir}")
    endforeach()
    set(abis "")
    foreach(lib IN LISTS A_EXTRACTOR_NATIVE_LIBS A_GAME_NATIVE_LIBS)
        _shimmy_apk_lib_split("${lib}" "${A_ABI}" lib_abi lib_path)
        _shimmy_apk_strip_lib(A "${lib_path}" "${adir}/stripped/${lib_abi}" lib_path)
        get_filename_component(name "${lib_path}" NAME)
        list(APPEND args --lib "${lib_abi}=${lib_path}")
        list(APPEND entries --entry "lib/${lib_abi}/${name}")
        list(APPEND abis "${lib_abi}")
    endforeach()
    list(REMOVE_DUPLICATES abis)
    foreach(abi IN LISTS abis)
        list(APPEND entries --entry "lib/${abi}/lib${A_EXTRACTOR_LIBRARY}.so")
        if(A_GAME_ACTIVITY STREQUAL "NATIVE")
            list(APPEND entries --entry "lib/${abi}/lib${A_GAME_NATIVE_LIBRARY}.so")
        endif()
    endforeach()
    _shimmy_apk_run(${pack} assemble ${args} ${lib_mode})
    _shimmy_apk_run(${pack} verify --apk "${adir}/unsigned.apk" ${entries} ${verify_mode})

    # apksigner signs with the caller's release keystore, or with a throwaway key for TEST_KEY.
    if(A_TEST_KEY)
        get_filename_component(java_bin "${A_JAVA}" DIRECTORY)
        find_program(SHIMMY_APK_KEYTOOL keytool HINTS "${java_bin}" "$ENV{JAVA_HOME}/bin")
        if(NOT SHIMMY_APK_KEYTOOL)
            message(FATAL_ERROR "shimmy_android_apk: TEST_KEY needs keytool from the JDK")
        endif()
        set(ENV{SHIMMY_APK_TEST_KEY_PASS} "shimmy-test-key")
        set(keystore "${work}/test-key.p12")
        if(NOT EXISTS "${keystore}")
            _shimmy_apk_run("${SHIMMY_APK_KEYTOOL}" -genkeypair -keystore "${keystore}" -storetype PKCS12
                -storepass:env SHIMMY_APK_TEST_KEY_PASS -alias test -keyalg RSA -keysize 2048 -validity 10000
                -dname "CN=Test Key")
        endif()
        set(sign_args --ks "${keystore}" --ks-pass env:SHIMMY_APK_TEST_KEY_PASS --ks-key-alias test)
    else()
        set(sign_args --ks "${A_KEYSTORE}")
        if(A_KEYSTORE_PASSWORD_FILE)
            list(APPEND sign_args --ks-pass "file:${A_KEYSTORE_PASSWORD_FILE}")
        else()
            list(APPEND sign_args --ks-pass "env:${A_KEYSTORE_PASSWORD_ENV}")
        endif()
        if(A_KEY_ALIAS)
            list(APPEND sign_args --ks-key-alias "${A_KEY_ALIAS}")
        endif()
        if(A_KEY_PASSWORD_FILE)
            list(APPEND sign_args --key-pass "file:${A_KEY_PASSWORD_FILE}")
        elseif(A_KEY_PASSWORD_ENV)
            list(APPEND sign_args --key-pass "env:${A_KEY_PASSWORD_ENV}")
        endif()
    endif()
    get_filename_component(out_dir "${A_OUTPUT}" DIRECTORY)
    if(out_dir)
        file(MAKE_DIRECTORY "${out_dir}")
    endif()
    set(apksigner "${A_JAVA}" -jar "${A_APKSIGNER_JAR}")
    _shimmy_apk_run(${apksigner} sign ${sign_args} --min-sdk-version ${A_MIN_SDK} --alignment-preserved true
        --out "${A_OUTPUT}" "${adir}/unsigned.apk")
    _shimmy_apk_run(${apksigner} verify --min-sdk-version ${A_MIN_SDK} "${A_OUTPUT}")
    _shimmy_apk_run(${pack} verify --apk "${A_OUTPUT}" ${entries} ${verify_mode})
    file(REMOVE "${adir}/unsigned.apk")
endfunction()

if(CMAKE_SCRIPT_MODE_FILE STREQUAL CMAKE_CURRENT_LIST_FILE)
    if(NOT DEFINED SHIMMY_APK_ARGS)
        message(FATAL_ERROR "Pass the shimmy_android_apk arguments as -DSHIMMY_APK_ARGS=<list>")
    endif()
    shimmy_android_apk(${SHIMMY_APK_ARGS})
endif()
