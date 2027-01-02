# SPDX-License-Identifier: MIT
# The same source names in every build of one commit. Pure CMake, for GCC and Clang.
#
#   shimmy_map_source_paths(<name>)
#       Writes /src/<name> in place of the source folder, and names relative to the build folder in place of the
#       build folder, into __FILE__ and the debug info of every C and C++ target made later in this folder and
#       below, fetched ones too. Two checkouts then give the same bytes, a compiler cache shares their objects,
#       and no release names a folder of the machine that built it. Call it before the targets exist.

include_guard(GLOBAL)

function(shimmy_map_source_paths name)
    if(NOT name MATCHES "^[A-Za-z0-9._-]+$")
        message(FATAL_ERROR "shimmy_map_source_paths: '${name}' is not a plain name")
    endif()
    if(MSVC)
        return()
    endif()
    set(maps "")
    # A compiler cache with a base folder names the sources relative to the build folder.
    cmake_path(RELATIVE_PATH CMAKE_SOURCE_DIR BASE_DIRECTORY "${CMAKE_BINARY_DIR}" OUTPUT_VARIABLE relative)
    if(NOT relative STREQUAL ".")
        list(APPEND maps "${relative}=/src/${name}")
    endif()
    # The last map that fits wins, so the build folder comes after the source folder it may lie in. A folder that is
    # reached through a link is known by both names.
    file(REAL_PATH "${CMAKE_SOURCE_DIR}" real_source)
    file(REAL_PATH "${CMAKE_BINARY_DIR}" real_binary)
    foreach(folder "${CMAKE_SOURCE_DIR}" "${real_source}")
        list(APPEND maps "${folder}=/src/${name}")
    endforeach()
    foreach(folder "${CMAKE_BINARY_DIR}" "${real_binary}")
        list(APPEND maps "${folder}=." "${folder}/=")
    endforeach()
    list(REMOVE_DUPLICATES maps)
    foreach(map IN LISTS maps)
        add_compile_options("$<$<COMPILE_LANGUAGE:C,CXX>:-ffile-prefix-map=${map}>")
    endforeach()
endfunction()
