# SPDX-License-Identifier: MIT
# Windows packages of a port, made by a pluggable packaging driver and signed by a pluggable Authenticode
# signing provider.
#
#   shimmy_register_windows_signing_provider(NAME <name> SIGNS ON SCRIPT <file.cmake>)
#   shimmy_register_windows_signing_provider(NAME <name> SIGNS OFF)
#       A provider that signs runs `cmake -DFILE=<file> -P <script>` and leaves <file> signed in place. The built
#       in provider `unsigned` signs nothing and has no script.
#
#   shimmy_register_windows_package_driver(NAME <name> EXTENSION exe|msi CONTAINER ON|OFF SCRIPT <file.cmake>)
#       A driver runs `cmake -DINPUT=<program> -DOUTPUT=<package> -DPRODUCT= -DVERSION= -DARCH= [-D<NAME>=<value>]
#       -P <script>` and writes <package>. CONTAINER ON means the package is a new file around the program, which
#       the provider signs too. Built in: `setup` (the single file setup program of the port) and `msi` (a
#       Windows Installer package).
#
#   shimmy_add_windows_package(TARGET <name> DRIVER <driver> SIGNING <provider> PRODUCT <p> VERSION <v>
#                              ARCH x86_64|x86|arm64 PROGRAM <executable target> OUTPUT_DIR <dir>
#                              [OPTIONS SHIMMY_PACKAGE_OPTION_<NAME>=<value>...] [DEPENDS <file>...])
#       Adds <name>, built with `cmake --build <dir> --target <name>`, which writes
#       <dir>/<p>-<v>-Windows-<arch>-Installer.<ext> and sets <name>_OUTPUT in the caller's scope. An option reaches
#       the driver as -D<NAME>=<value>, and none has a default. The program must pass the release gate of
#       tools/shimmy_pe_check.h before and after signing, so a Debug or unstripped program is never packaged. Call
#       shimmy_strip_on_link and shimmy_add_win32_manifest_and_icon with an icon on it. Does nothing when the
#       target platform is not Windows.

include_guard(GLOBAL)
include(CMakeParseArguments)
include("${CMAKE_CURRENT_LIST_DIR}/ShimmyHostTool.cmake")

function(shimmy_register_windows_signing_provider)
    cmake_parse_arguments(PARSE_ARGV 0 S "" "NAME;SIGNS;SCRIPT" "")
    if(NOT S_NAME OR NOT "${S_SIGNS}" MATCHES "^(ON|OFF)$" OR S_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "shimmy_register_windows_signing_provider takes NAME and SIGNS ON|OFF, got: ${ARGN}")
        return()
    endif()
    if((S_SIGNS AND NOT S_SCRIPT) OR (NOT S_SIGNS AND S_SCRIPT))
        message(FATAL_ERROR "signing provider ${S_NAME}: SCRIPT is given exactly when SIGNS is ON")
        return()
    endif()
    set_property(GLOBAL PROPERTY "SHIMMY_SIGNING_${S_NAME}_SIGNS" "${S_SIGNS}")
    set_property(GLOBAL PROPERTY "SHIMMY_SIGNING_${S_NAME}_SCRIPT" "${S_SCRIPT}")
endfunction()

function(shimmy_register_windows_package_driver)
    cmake_parse_arguments(PARSE_ARGV 0 D "" "NAME;EXTENSION;CONTAINER;SCRIPT" "")
    if(NOT D_NAME OR NOT "${D_EXTENSION}" MATCHES "^(exe|msi)$" OR NOT "${D_CONTAINER}" MATCHES "^(ON|OFF)$"
       OR NOT D_SCRIPT OR D_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "shimmy_register_windows_package_driver takes NAME, EXTENSION exe|msi, CONTAINER ON|OFF "
            "and SCRIPT, got: ${ARGN}")
        return()
    endif()
    set_property(GLOBAL PROPERTY "SHIMMY_PACKAGE_${D_NAME}_EXTENSION" "${D_EXTENSION}")
    set_property(GLOBAL PROPERTY "SHIMMY_PACKAGE_${D_NAME}_CONTAINER" "${D_CONTAINER}")
    set_property(GLOBAL PROPERTY "SHIMMY_PACKAGE_${D_NAME}_SCRIPT" "${D_SCRIPT}")
endfunction()

# Builds the release gate for the build machine.
function(shimmy_pe_release_tool out)
    set(tools "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../tools")
    shimmy_host_tool(checker NAME shimmy_pe_check
        SOURCES "${tools}/shimmy_pe_check_main.c" "${tools}/shimmy_pe_check.c" DEPENDS "${tools}/shimmy_pe_check.h")
    set(${out} "${checker}" PARENT_SCOPE)
endfunction()

function(shimmy_add_windows_package)
    cmake_parse_arguments(PARSE_ARGV 0 W "" "TARGET;DRIVER;SIGNING;PRODUCT;VERSION;ARCH;PROGRAM;OUTPUT_DIR"
        "OPTIONS;DEPENDS")
    foreach(var TARGET DRIVER SIGNING PRODUCT VERSION ARCH PROGRAM OUTPUT_DIR)
        if(NOT W_${var})
            message(FATAL_ERROR "shimmy_add_windows_package requires ${var}")
            return()
        endif()
    endforeach()
    if(W_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "shimmy_add_windows_package: unknown arguments ${W_UNPARSED_ARGUMENTS}")
        return()
    endif()
    if(NOT W_ARCH MATCHES "^(x86_64|x86|arm64)$")
        message(FATAL_ERROR "shimmy_add_windows_package: ARCH is x86_64, x86 or arm64, not '${W_ARCH}'")
        return()
    endif()
    get_property(extension GLOBAL PROPERTY "SHIMMY_PACKAGE_${W_DRIVER}_EXTENSION")
    if(NOT extension)
        message(FATAL_ERROR "shimmy_add_windows_package: no packaging driver '${W_DRIVER}' is registered")
        return()
    endif()
    get_property(signs GLOBAL PROPERTY "SHIMMY_SIGNING_${W_SIGNING}_SIGNS")
    if("${signs}" STREQUAL "")
        message(FATAL_ERROR "shimmy_add_windows_package: no signing provider '${W_SIGNING}' is registered")
        return()
    endif()
    set(options "")
    foreach(option IN LISTS W_OPTIONS)
        if(NOT option MATCHES "^SHIMMY_PACKAGE_OPTION_[A-Z_]+=")
            message(FATAL_ERROR "shimmy_add_windows_package: an option is SHIMMY_PACKAGE_OPTION_<NAME>=<value>, "
                "not '${option}'")
            return()
        endif()
        list(APPEND options "-D${option}")
    endforeach()
    if(NOT WIN32)
        return()
    endif()
    get_property(driver_script GLOBAL PROPERTY "SHIMMY_PACKAGE_${W_DRIVER}_SCRIPT")
    get_property(container GLOBAL PROPERTY "SHIMMY_PACKAGE_${W_DRIVER}_CONTAINER")
    get_property(signing_script GLOBAL PROPERTY "SHIMMY_SIGNING_${W_SIGNING}_SCRIPT")
    shimmy_pe_release_tool(checker)
    set(output "${W_OUTPUT_DIR}/${W_PRODUCT}-${W_VERSION}-Windows-${W_ARCH}-Installer.${extension}")
    add_custom_command(
        OUTPUT "${output}"
        COMMAND "${CMAKE_COMMAND}" "-DPRODUCT=${W_PRODUCT}" "-DVERSION=${W_VERSION}" "-DARCH=${W_ARCH}"
            "-DPROGRAM=$<TARGET_FILE:${W_PROGRAM}>" "-DOUTPUT=${output}" "-DPE_CHECK=${checker}" "-DSIGNS=${signs}"
            "-DSIGNING_SCRIPT=${signing_script}" "-DCONTAINER=${container}" "-DDRIVER_SCRIPT=${driver_script}"
            ${options} -P "${CMAKE_CURRENT_FUNCTION_LIST_FILE}"
        DEPENDS ${W_PROGRAM} "${driver_script}" ${signing_script} ${W_DEPENDS} "${CMAKE_CURRENT_FUNCTION_LIST_FILE}"
        COMMENT "Packaging ${output} with the ${W_DRIVER} driver"
        VERBATIM
    )
    add_custom_target(${W_TARGET} DEPENDS "${output}")
    set(${W_TARGET}_OUTPUT "${output}" PARENT_SCOPE)
endfunction()

# Runs one step of a package and stops the build when it fails.
function(_shimmy_package_step what)
    execute_process(COMMAND ${ARGN} RESULT_VARIABLE status)
    if(NOT status EQUAL 0)
        message(FATAL_ERROR "ShimmyWindowsPackage: ${what} failed (${status})")
    endif()
endfunction()

# Signs a file and gates it when it is a program.
function(_shimmy_package_sign file)
    if(NOT SIGNS)
        return()
    endif()
    _shimmy_package_step("signing ${file}" "${CMAKE_COMMAND}" "-DFILE=${file}" -P "${SIGNING_SCRIPT}")
    if(file MATCHES "\\.exe$")
        _shimmy_package_step("the release gate of the signed ${file}" "${PE_CHECK}" release "${file}" signed)
    endif()
endfunction()

# Gates, signs and packages PROGRAM into OUTPUT.
function(shimmy_windows_package_build)
    foreach(var PRODUCT VERSION ARCH PROGRAM OUTPUT PE_CHECK DRIVER_SCRIPT)
        if(NOT ${var})
            message(FATAL_ERROR "ShimmyWindowsPackage: ${var} is required")
            return()
        endif()
    endforeach()
    _shimmy_package_step("the release gate of ${PROGRAM}" "${PE_CHECK}" release "${PROGRAM}" unsigned)
    get_filename_component(output_dir "${OUTPUT}" DIRECTORY)
    get_filename_component(output_name "${OUTPUT}" NAME)
    get_filename_component(program_name "${PROGRAM}" NAME)
    set(stage "${output_dir}/.package-stage-${output_name}")
    file(REMOVE_RECURSE "${stage}")
    file(MAKE_DIRECTORY "${stage}")
    file(COPY "${PROGRAM}" DESTINATION "${stage}")
    set(staged "${stage}/${program_name}")
    _shimmy_package_sign("${staged}")
    set(definitions "")
    get_cmake_property(names VARIABLES)
    foreach(name IN LISTS names)
        if(name MATCHES "^SHIMMY_PACKAGE_OPTION_(.+)$")
            list(APPEND definitions "-D${CMAKE_MATCH_1}=${${name}}")
        endif()
    endforeach()
    file(REMOVE "${OUTPUT}")
    _shimmy_package_step("the packaging driver ${DRIVER_SCRIPT}" "${CMAKE_COMMAND}" "-DINPUT=${staged}"
        "-DOUTPUT=${OUTPUT}" "-DPRODUCT=${PRODUCT}" "-DVERSION=${VERSION}" "-DARCH=${ARCH}" ${definitions}
        -P "${DRIVER_SCRIPT}")
    if(CONTAINER)
        _shimmy_package_sign("${OUTPUT}")
    endif()
    file(REMOVE_RECURSE "${stage}")
endfunction()

shimmy_register_windows_signing_provider(NAME unsigned SIGNS OFF)
shimmy_register_windows_package_driver(NAME setup EXTENSION exe CONTAINER OFF
    SCRIPT "${CMAKE_CURRENT_LIST_DIR}/ShimmyPackageSetup.cmake")
shimmy_register_windows_package_driver(NAME msi EXTENSION msi CONTAINER ON
    SCRIPT "${CMAKE_CURRENT_LIST_DIR}/ShimmyPackageMsi.cmake")

if(CMAKE_SCRIPT_MODE_FILE AND CMAKE_SCRIPT_MODE_FILE STREQUAL CMAKE_CURRENT_LIST_FILE)
    shimmy_windows_package_build()
endif()
