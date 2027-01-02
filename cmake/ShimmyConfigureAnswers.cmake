# SPDX-License-Identifier: MIT
# Keeps what a pinned dependency asked the compiler and the system while CMake configured it ("Looking for",
# "Performing Test"), so a fresh build tree does not ask it all again. SDL3 alone asks some 200 questions.
#
#   shimmy_answers_begin(<name> DIRECTORY <dir> [READ_ONLY] [FILES <file>...])
#       Loads the kept answers of the dependency whose options start with <NAME>_ without its trailing digits
#       (SDL_ for SDL3). FILES are those that name its pin and set its options. Call it right before
#       FetchContent_MakeAvailable, in the same scope as shimmy_answers_end. <dir> is a folder that the build
#       trees of a machine share, such as FETCHCONTENT_BASE_DIR. An empty one keeps nothing. READ_ONLY reads
#       answers and writes none.
#
#   shimmy_answers_end()
#       Keeps the answers that came since, when shimmy_answers_begin found none.
#
# The answers lie in one file per key. The key holds all that an answer depends on: CMake, the compilers, their
# flags, the toolchain file, the installed packages, the pin and the options of the dependency. Another value of
# any of them is another file. A machine with no dpkg database cannot name its packages, so it keeps nothing.

include_guard(GLOBAL)

# Answers the names of the INTERNAL cache entries, where CMake and its modules store such answers.
function(_shimmy_answers_entries out)
    get_directory_property(names CACHE_VARIABLES)
    set(found "")
    foreach(name IN LISTS names)
        get_property(type CACHE "${name}" PROPERTY TYPE)
        # CMake writes the first ones itself for each tree, and the others hold a path of the tree.
        if(type STREQUAL "INTERNAL"
           AND NOT name MATCHES "^CMAKE_|^FIND_PACKAGE_MESSAGE_DETAILS_|_(SOURCE|BINARY)_DIR$|-ADVANCED$")
            list(APPEND found "${name}")
        endif()
    endforeach()
    set(${out} "${found}" PARENT_SCOPE)
endfunction()

# Answers the key of the answers of a dependency.
function(_shimmy_answers_key out name files)
    file(SHA256 /var/lib/dpkg/status packages)
    # Libraries laid by hand are in no package.
    file(GLOB local_files /usr/local/include/* /usr/local/lib/*.a /usr/local/lib/*.so* /usr/local/lib/pkgconfig/*
        /usr/local/share/pkgconfig/*)
    set(key "${name}\n${packages}\n${local_files}\n")
    foreach(file IN LISTS files CMAKE_CURRENT_FUNCTION_LIST_FILE CMAKE_TOOLCHAIN_FILE)
        if(file)
            file(SHA256 "${file}" hash)
            string(APPEND key "${hash}\n")
        endif()
    endforeach()
    string(TOUPPER "${CMAKE_BUILD_TYPE}" config)
    set(read CMAKE_VERSION CMAKE_BUILD_TYPE CMAKE_SYSTEM_NAME CMAKE_SYSTEM_PROCESSOR CMAKE_SIZEOF_VOID_P CMAKE_SYSROOT
        CMAKE_PREFIX_PATH CMAKE_FIND_ROOT_PATH CMAKE_LIBRARY_ARCHITECTURE CMAKE_POSITION_INDEPENDENT_CODE
        CMAKE_EXE_LINKER_FLAGS CMAKE_EXE_LINKER_FLAGS_${config} CMAKE_SHARED_LINKER_FLAGS CMAKE_REQUIRED_FLAGS
        CMAKE_REQUIRED_DEFINITIONS CMAKE_REQUIRED_INCLUDES CMAKE_REQUIRED_LIBRARIES CMAKE_REQUIRED_LINK_OPTIONS
        CMAKE_TRY_COMPILE_TARGET_TYPE CMAKE_TRY_COMPILE_CONFIGURATION ANDROID_ABI ANDROID_PLATFORM)
    foreach(lang C CXX)
        list(APPEND read CMAKE_${lang}_COMPILER CMAKE_${lang}_COMPILER_ID CMAKE_${lang}_COMPILER_VERSION
            CMAKE_${lang}_COMPILER_TARGET CMAKE_${lang}_FLAGS CMAKE_${lang}_FLAGS_${config} CMAKE_${lang}_STANDARD
            CMAKE_${lang}_EXTENSIONS)
    endforeach()
    string(TOUPPER "${name}" prefix)
    string(REGEX REPLACE "[0-9]+$" "" prefix "${prefix}")
    get_directory_property(options CACHE_VARIABLES)
    list(FILTER options INCLUDE REGEX "^${prefix}_")
    list(SORT options)
    foreach(variable IN LISTS read options)
        string(APPEND key "${variable}=${${variable}}\n")
    endforeach()
    foreach(variable PKG_CONFIG_PATH PKG_CONFIG_LIBDIR PKG_CONFIG_SYSROOT_DIR CPATH C_INCLUDE_PATH LIBRARY_PATH
            CMAKE_PREFIX_PATH)
        string(APPEND key "env ${variable}=$ENV{${variable}}\n")
    endforeach()
    # A key with a path of this tree would be of use to no other tree.
    string(REPLACE "${CMAKE_BINARY_DIR}" "<build>" key "${key}")
    string(REPLACE "${CMAKE_SOURCE_DIR}" "<source>" key "${key}")
    string(SHA256 key "${key}")
    set(${out} "${key}" PARENT_SCOPE)
endfunction()

function(shimmy_answers_begin name)
    cmake_parse_arguments(PARSE_ARGV 1 arg "READ_ONLY" "DIRECTORY" "FILES")
    if(arg_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "shimmy_answers_begin: unknown arguments ${arg_UNPARSED_ARGUMENTS}")
    endif()
    set(shimmy_answers_file "" PARENT_SCOPE)
    # This tree has its answers since an earlier configure.
    if(DEFINED CACHE{SHIMMY_ANSWERS_${name}})
        return()
    endif()
    set(SHIMMY_ANSWERS_${name} ON CACHE INTERNAL "${name} was configured in this tree")
    if(NOT arg_DIRECTORY OR NOT EXISTS /var/lib/dpkg/status)
        return()
    endif()
    _shimmy_answers_key(key "${name}" "${arg_FILES}")
    string(TOLOWER "${name}" lower)
    set(kept "${arg_DIRECTORY}/${lower}-answers-${key}.cmake")
    if(EXISTS "${kept}")
        include("${kept}")
        message(STATUS "${name}: configure answers from ${kept}")
    elseif(NOT arg_READ_ONLY)
        _shimmy_answers_entries(before)
        set(shimmy_answers_before "${before}" PARENT_SCOPE)
        set(shimmy_answers_file "${kept}" PARENT_SCOPE)
    endif()
endfunction()

function(shimmy_answers_end)
    if(NOT shimmy_answers_file)
        return()
    endif()
    _shimmy_answers_entries(names)
    if(shimmy_answers_before)
        list(REMOVE_ITEM names ${shimmy_answers_before})
    endif()
    list(SORT names)
    set(content "")
    foreach(name IN LISTS names)
        set(value "$CACHE{${name}}")
        # An answer with a path of this tree is wrong in another tree, which then asks for that one itself.
        string(FIND "${value}" "${CMAKE_BINARY_DIR}" in_build)
        string(FIND "${value}" "${CMAKE_SOURCE_DIR}" in_source)
        if(in_build EQUAL -1 AND in_source EQUAL -1)
            string(APPEND content "if(NOT DEFINED CACHE{${name}})\n"
                "    set(${name} [==[${value}]==] CACHE INTERNAL \"\")\nendif()\n")
        endif()
    endforeach()
    # Written beside the target and renamed: another configure sees no file or a whole one.
    string(RANDOM LENGTH 8 suffix)
    file(WRITE "${shimmy_answers_file}.${suffix}" "${content}")
    file(RENAME "${shimmy_answers_file}.${suffix}" "${shimmy_answers_file}")
    message(STATUS "Kept configure answers in ${shimmy_answers_file}")
endfunction()
