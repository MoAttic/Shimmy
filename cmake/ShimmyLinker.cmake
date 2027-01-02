# SPDX-License-Identifier: MIT
# The linker of a port, and ThinLTO for its release programs with a bounded cache. Pure CMake. Include it
# after project(), since it reads the compiler.
#
#   shimmy_linker_global()
#       Links every program, library and module made later in this folder and below with SHIMMY_LINKER, a name
#       the compiler driver knows, such as lld or mold. Empty keeps the linker of the toolchain. lld must be
#       installed when it is named. Call it before the targets exist.
#
#   shimmy_thin_lto(<target>...)
#       Links Release and MinSizeRel programs, shared libraries and modules through ThinLTO with lld. The
#       objects of an ELF or Android library hold native code and bitcode, so a linker without ThinLTO reads
#       them too. Windows has no such objects: there a library holds bitcode alone, and all that link it need
#       lld. The cache of SHIMMY_THINLTO_CACHE_DIR keeps finished code between links and never grows past
#       2 GiB. Does nothing while SHIMMY_THIN_LTO is off, which is the default of a port.
#
#   shimmy_thin_lto_global()
#       Gives the objects of every C and C++ target made later in this folder and below their ThinLTO bitcode,
#       for a port with many libraries. The shipped programs still name themselves with shimmy_thin_lto, and a
#       test program links the native code at no cost.
#
#   shimmy_third_party_no_lto(<directory>)
#       Keeps the static libraries of a fetched project out of ThinLTO, so their objects are the
#       same in every build and an object cache can share them.

include_guard(GLOBAL)
include("${CMAKE_CURRENT_LIST_DIR}/ShimmyLlvm.cmake")

set(SHIMMY_LINKER "" CACHE STRING "Linker of the compiler driver (-fuse-ld=NAME), empty for that of the toolchain")

# Bitcode is read only by the lld of its own release.
set(shimmy_linker_major "${SHIMMY_LLVM_MAJOR}")
if(CMAKE_C_COMPILER_ID STREQUAL "Clang")
    string(REGEX MATCH "^[0-9]+" shimmy_linker_major "${CMAKE_C_COMPILER_VERSION}")
endif()
if(NOT SHIMMY_LLD AND NOT EMSCRIPTEN AND NOT MSVC AND NOT APPLE)
    shimmy_find_llvm_tool(shimmy_linker_lld ld.lld MAJOR ${shimmy_linker_major})
    if(shimmy_linker_lld)
        set(SHIMMY_LLD "${shimmy_linker_lld}" CACHE FILEPATH "lld of the release of the compiler" FORCE)
    endif()
endif()

# A port asks for ThinLTO. Shimmy takes it for its own programs when it is built alone.
set(shimmy_thin_lto_default OFF)
if(PROJECT_NAME STREQUAL "Shimmy" AND PROJECT_IS_TOP_LEVEL AND CMAKE_C_COMPILER_ID STREQUAL "Clang" AND SHIMMY_LLD
   AND NOT WIN32 AND NOT CMAKE_C_FLAGS MATCHES "-fsanitize=")
    set(shimmy_thin_lto_default ON)
endif()
option(SHIMMY_THIN_LTO "Link release programs through ThinLTO with lld" ${shimmy_thin_lto_default})
set(SHIMMY_THINLTO_CACHE_DIR "${CMAKE_BINARY_DIR}/thinlto-cache" CACHE PATH "Folder of the ThinLTO object cache")
set(SHIMMY_THINLTO_JOBS "all" CACHE STRING "Threads of one ThinLTO link, a number or all")

function(shimmy_linker_global)
    if(SHIMMY_LINKER STREQUAL "")
        return()
    endif()
    if(MSVC OR APPLE OR EMSCRIPTEN)
        message(FATAL_ERROR "SHIMMY_LINKER ${SHIMMY_LINKER} needs an ELF, MinGW or Android target")
    endif()
    if(SHIMMY_LINKER STREQUAL "lld" AND NOT SHIMMY_LLD)
        message(FATAL_ERROR "SHIMMY_LINKER is lld, and no ld.lld of the release of the compiler was found. "
            "Fix: install it, or name its folder in SHIMMY_LLVM_BIN_DIR.")
    endif()
    foreach(kind EXE SHARED MODULE)
        set(flags "${CMAKE_${kind}_LINKER_FLAGS}")
        string(FIND " ${flags} " " -fuse-ld=${SHIMMY_LINKER} " at)
        if(at LESS 0)
            set(CMAKE_${kind}_LINKER_FLAGS "${flags} -fuse-ld=${SHIMMY_LINKER}" PARENT_SCOPE)
        endif()
    endforeach()
endfunction()

# Answers the ThinLTO flags of an object, or stops when this build cannot link them.
function(_shimmy_thin_lto_objects out)
    if(NOT CMAKE_C_COMPILER_ID STREQUAL "Clang" OR NOT SHIMMY_LLD OR MSVC)
        message(FATAL_ERROR "SHIMMY_THIN_LTO needs Clang and its own ld.lld on an ELF, MinGW or Android target")
    endif()
    if(WIN32)
        # Only an LLVM archiver writes the symbol table of a library that holds bitcode alone.
        if(NOT CMAKE_AR MATCHES "llvm-ar")
            message(FATAL_ERROR "SHIMMY_THIN_LTO needs llvm-ar on Windows, and CMAKE_AR is ${CMAKE_AR}")
        endif()
        set(${out} -flto=thin PARENT_SCOPE)
    else()
        set(${out} -flto=thin -ffat-lto-objects PARENT_SCOPE)
    endif()
endfunction()

function(shimmy_thin_lto_global)
    if(NOT SHIMMY_THIN_LTO)
        return()
    endif()
    _shimmy_thin_lto_objects(objects)
    add_compile_options(
        "$<$<AND:$<CONFIG:Release,MinSizeRel>,$<COMPILE_LANGUAGE:C,CXX>>:${objects}>")
    if(WIN32)
        # Every link reads bitcode, those of the tests too.
        add_link_options("$<$<CONFIG:Release,MinSizeRel>:--ld-path=${SHIMMY_LLD}>")
    endif()
endfunction()

function(shimmy_thin_lto)
    if(NOT SHIMMY_THIN_LTO)
        return()
    endif()
    _shimmy_thin_lto_objects(objects)
    set(release "$<CONFIG:Release,MinSizeRel>")
    set(link ${objects} "--ld-path=${SHIMMY_LLD}"
        "-Wl,--thinlto-cache-dir=${SHIMMY_THINLTO_CACHE_DIR}"
        "-Wl,--thinlto-cache-policy=cache_size_bytes=2g"
        "-Wl,--thinlto-jobs=${SHIMMY_THINLTO_JOBS}")
    if(NOT WIN32)
        # Clang reads the bitcode of a fat object only when the linker is named plain ld.lld.
        list(APPEND link "-Wl,--fat-lto-objects")
    endif()
    foreach(target IN LISTS ARGN)
        target_compile_options(${target} PRIVATE "$<$<AND:${release},$<COMPILE_LANGUAGE:C,CXX>>:${objects}>")
        get_target_property(type ${target} TYPE)
        if(type MATCHES "^(EXECUTABLE|SHARED_LIBRARY|MODULE_LIBRARY)$")
            target_link_options(${target} PRIVATE "$<${release}:${link}>")
        endif()
    endforeach()
endfunction()

function(shimmy_third_party_no_lto directory)
    if(MSVC)
        return()
    endif()
    get_property(targets DIRECTORY "${directory}" PROPERTY BUILDSYSTEM_TARGETS)
    foreach(target IN LISTS targets)
        get_target_property(type ${target} TYPE)
        if(type STREQUAL "STATIC_LIBRARY")
            target_compile_options(${target} PRIVATE -fno-lto)
        endif()
    endforeach()
endfunction()
