# SPDX-License-Identifier: MIT
# Build cache helpers. Pure CMake.
#
#   shimmy_thin_lto(<target>...)
#       Links Release and MinSizeRel programs through ThinLTO with ld.lld. The objects of a library
#       hold native code and bitcode, so a linker without ThinLTO reads them too. The cache of
#       SHIMMY_THINLTO_CACHE_DIR keeps finished code between links and never grows past 2 GiB.
#       Does nothing while SHIMMY_THIN_LTO is off, which is the default without Clang,
#       ld.lld or ELF and inside a port.
#
#   shimmy_third_party_no_lto(<directory>)
#       Keeps the static libraries of a fetched project out of ThinLTO, so their objects are the
#       same in every build and an object cache can share them.

include_guard(GLOBAL)

set(shimmy_thin_lto_default OFF)
if(CMAKE_C_COMPILER_ID STREQUAL "Clang" AND NOT EMSCRIPTEN AND NOT WIN32)
    string(REGEX MATCH "^[0-9]+" shimmy_clang_major "${CMAKE_C_COMPILER_VERSION}")
    find_program(SHIMMY_LLD NAMES ld.lld-${shimmy_clang_major} ld.lld)
    if(SHIMMY_LLD AND PROJECT_IS_TOP_LEVEL AND NOT CMAKE_C_FLAGS MATCHES "-fsanitize=")
        set(shimmy_thin_lto_default ON)
    endif()
endif()
option(SHIMMY_THIN_LTO "Link release programs through ThinLTO with ld.lld" ${shimmy_thin_lto_default})
set(SHIMMY_THINLTO_CACHE_DIR "${CMAKE_BINARY_DIR}/thinlto-cache" CACHE PATH "Folder of the ThinLTO object cache")
set(SHIMMY_THINLTO_JOBS "all" CACHE STRING "Threads of one ThinLTO link, a number or all")

function(shimmy_thin_lto)
    if(NOT SHIMMY_THIN_LTO)
        return()
    endif()
    if(NOT SHIMMY_LLD)
        message(FATAL_ERROR "SHIMMY_THIN_LTO needs Clang and ld.lld on an ELF target")
    endif()
    set(release "$<OR:$<CONFIG:Release>,$<CONFIG:MinSizeRel>>")
    foreach(target IN LISTS ARGN)
        target_compile_options(${target} PRIVATE "$<${release}:-flto=thin;-ffat-lto-objects>")
        get_target_property(type ${target} TYPE)
        if(type STREQUAL "EXECUTABLE")
            target_link_options(${target} PRIVATE
                "$<${release}:-flto=thin;-ffat-lto-objects;--ld-path=${SHIMMY_LLD}>"
                "$<${release}:-Wl,--thinlto-cache-dir=${SHIMMY_THINLTO_CACHE_DIR}>"
                "$<${release}:-Wl,--thinlto-cache-policy=cache_size_bytes=2g>"
                "$<${release}:-Wl,--thinlto-jobs=${SHIMMY_THINLTO_JOBS}>"
                # Clang reads the bitcode of a fat object only when the linker is named plain ld.lld.
                "$<${release}:-Wl,--fat-lto-objects>")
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
