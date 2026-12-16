# SPDX-License-Identifier: MIT
# Fails when a core binary needs an X11 library anywhere in its resolved runtime dependency tree.
# BINARIES lists the core binaries. EXPECT_X11 optionally names the X11 plugin, which must need
# libX11, so the check proves it can see an X11 dependency at all.

set(SHIMMY_X11_LIBRARY_REGEX "^lib(X11|X11-xcb|xcb|Xext|Xau|Xdmcp)[.-]")

function(shimmy_runtime_libraries out_var kind binary)
    file(GET_RUNTIME_DEPENDENCIES
        ${kind} "${binary}"
        RESOLVED_DEPENDENCIES_VAR resolved
        UNRESOLVED_DEPENDENCIES_VAR unresolved
    )
    set(${out_var} ${resolved} ${unresolved} PARENT_SCOPE)
endfunction()

if(NOT BINARIES)
    message(FATAL_ERROR "ShimmyCheckNoX11: BINARIES is empty. Fix: pass -DBINARIES=<core binaries>.")
endif()

foreach(binary IN LISTS BINARIES)
    if(NOT EXISTS "${binary}")
        message(FATAL_ERROR "ShimmyCheckNoX11: ${binary} does not exist. Fix: build it first.")
    endif()
    shimmy_runtime_libraries(libs EXECUTABLES "${binary}")
    list(LENGTH libs lib_count)
    foreach(lib IN LISTS libs)
        get_filename_component(lib_name "${lib}" NAME)
        if(lib_name MATCHES "${SHIMMY_X11_LIBRARY_REGEX}")
            message(FATAL_ERROR "ShimmyCheckNoX11: ${binary} needs ${lib}. Fix: keep X11 code inside shimmy_backend_x11.")
        endif()
    endforeach()
    message(STATUS "ShimmyCheckNoX11: ${binary} needs ${lib_count} libraries and none is X11")
endforeach()

if(EXPECT_X11)
    shimmy_runtime_libraries(plugin_libs MODULES "${EXPECT_X11}")
    set(found_x11 FALSE)
    foreach(lib IN LISTS plugin_libs)
        get_filename_component(lib_name "${lib}" NAME)
        if(lib_name MATCHES "^libX11[.]")
            set(found_x11 TRUE)
        endif()
    endforeach()
    if(NOT found_x11)
        message(FATAL_ERROR "ShimmyCheckNoX11: ${EXPECT_X11} shows no libX11 dependency, so the check cannot see X11.")
    endif()
    message(STATUS "ShimmyCheckNoX11: ${EXPECT_X11} needs libX11 as expected")
endif()
