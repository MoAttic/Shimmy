# SPDX-License-Identifier: MIT
# Fails when a core binary needs an X11 library anywhere in its resolved runtime dependency tree.
# BINARIES lists the core binaries. X11 is reached only through dlopen of libX11.so.6 at run time.

set(SHIMMY_X11_LIBRARY_REGEX "^lib(X11|X11-xcb|xcb|Xext|Xau|Xdmcp)[.-]")

if(NOT BINARIES)
    message(FATAL_ERROR "ShimmyCheckNoX11: BINARIES is empty. Fix: pass -DBINARIES=<core binaries>.")
endif()

foreach(binary IN LISTS BINARIES)
    if(NOT EXISTS "${binary}")
        message(FATAL_ERROR "ShimmyCheckNoX11: ${binary} does not exist. Fix: build it first.")
    endif()
    file(GET_RUNTIME_DEPENDENCIES
        EXECUTABLES "${binary}"
        RESOLVED_DEPENDENCIES_VAR resolved
        UNRESOLVED_DEPENDENCIES_VAR unresolved
    )
    set(libs ${resolved} ${unresolved})
    list(LENGTH libs lib_count)
    foreach(lib IN LISTS libs)
        get_filename_component(lib_name "${lib}" NAME)
        if(lib_name MATCHES "${SHIMMY_X11_LIBRARY_REGEX}")
            message(FATAL_ERROR "ShimmyCheckNoX11: ${binary} needs ${lib}. Fix: call Xlib only through the dlopen table in src/shimmy_backend_x11.c.")
        endif()
    endforeach()
    message(STATUS "ShimmyCheckNoX11: ${binary} needs ${lib_count} libraries and none is X11")
endforeach()
