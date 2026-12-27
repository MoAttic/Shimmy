# SPDX-License-Identifier: MIT
# The judgment of ShimmyCheckNoSDL.cmake and ShimmyCheckNoX11.cmake on stand-in symbol and library
# lists. The build runs both checks on the real archive and binaries.
#   cmake -P tests/cmake/link_checks_test.cmake
cmake_minimum_required(VERSION 3.25)
get_filename_component(root "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
include("${CMAKE_CURRENT_LIST_DIR}/recorder.cmake")

set(NM nm)
set(ARCHIVE libshimmy.a)

function(check_symbols status symbols)
    forget()
    set_property(GLOBAL PROPERTY NEXT_STATUS ${status})
    set_property(GLOBAL PROPERTY NEXT_OUTPUT "${symbols}")
    include("${root}/cmake/ShimmyCheckNoSDL.cmake")
endfunction()

check_symbols(0 "0000 T shimmy_fs_write\n U memcpy\n")
expect_nothing_refused("a core archive without SDL passes")
expect_in(RAN "nm libshimmy.a" "the symbols of the archive are listed")
check_symbols(0 "0000 T shimmy_fs_write\n U SDL_Init\n")
expect_in(REFUSED "names SDL_Init" "an SDL symbol in the core is refused")
check_symbols(1 "x")
expect_in(REFUSED "cannot list" "a failed listing is refused")
check_symbols(0 "")
expect_in(REFUSED "cannot list" "an empty listing is refused")

function(check_libraries binaries needs)
    forget()
    set_property(GLOBAL PROPERTY NEEDS "${needs}")
    set(BINARIES "${binaries}")
    include("${root}/cmake/ShimmyCheckNoX11.cmake")
endfunction()

set(binary "${CMAKE_CURRENT_LIST_FILE}")
check_libraries("${binary}" "/usr/lib/libc.so.6;/usr/lib/libwayland-client.so.0;/usr/lib/libxkbcommon.so.0")
expect_nothing_refused("Wayland libraries pass")
foreach(library libX11.so.6 libX11-xcb.so.1 libxcb.so.1 libXext.so.6 libXau.so.6 libXdmcp.so.6)
    check_libraries("${binary}" "/usr/lib/${library}")
    expect_in(REFUSED "needs /usr/lib/${library}" "a binary that needs ${library} is refused")
endforeach()
check_libraries("" "")
expect_in(REFUSED "BINARIES is empty" "an empty list is refused")
check_libraries("${root}/no-such-binary" "")
expect_in(REFUSED "does not exist" "a missing binary is refused")
