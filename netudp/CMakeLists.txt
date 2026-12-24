# SPDX-License-Identifier: MIT
cmake_minimum_required(VERSION 3.25)
project(ShimmyNetUdp VERSION 0.1.0 LANGUAGES C)

set(CMAKE_C_STANDARD 23)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

option(SHIMMY_NETUDP_BUILD_TESTS "Build the UDP backend tests" ${PROJECT_IS_TOP_LEVEL})
option(SHIMMY_NETUDP_SANITIZE "Build with the address and undefined behavior sanitizers" OFF)

# The engine supplies the plugin contract, the cookie and the conformance checks. A game that
# already builds the engine has its targets, and a build of this folder alone names the source.
if(NOT TARGET motech_net)
    if(NOT MOTECH_SOURCE_DIR)
        message(FATAL_ERROR "Set MOTECH_SOURCE_DIR to a MoTech source tree with ABI 2.0.")
    endif()
    set(MOTECH_BUILD_TESTS OFF)
    set(MOTECH_BUILD_GUARD OFF)
    add_subdirectory("${MOTECH_SOURCE_DIR}" motech EXCLUDE_FROM_ALL)
endif()

add_library(shimmy_netudp_flags INTERFACE)
if(MSVC)
    target_compile_options(shimmy_netudp_flags INTERFACE /W4)
else()
    target_compile_options(shimmy_netudp_flags INTERFACE
        -Wall -Wextra -Wpedantic -Werror -Wconversion -Wsign-conversion -Wshadow -Wvla
        -Wstrict-prototypes -Wmissing-prototypes -Wcast-qual -Wwrite-strings -Wundef
        -Wdouble-promotion -Wformat=2 -Wimplicit-fallthrough)
endif()
if(UNIX)
    # Interface lists, random bytes and the IPv6 options are outside plain POSIX.
    target_compile_definitions(shimmy_netudp_flags INTERFACE _DEFAULT_SOURCE _DARWIN_C_SOURCE)
endif()

if(SHIMMY_NETUDP_SANITIZE)
    add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer
                        -fno-sanitize-recover=all)
    add_link_options(-fsanitize=address,undefined)
endif()

# Monocypher 4.0.2 is in the public domain and stays unchanged.
add_library(shimmy_monocypher STATIC
    vendor/monocypher/monocypher.c vendor/monocypher/monocypher-ed25519.c)
target_include_directories(shimmy_monocypher SYSTEM PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/vendor/monocypher")

add_library(shimmy_netudp STATIC
    src/cpace.c src/exchange.c src/join_client.c src/join_host.c src/limit.c src/peer.c
    src/reliable.c src/seal.c src/transport.c src/wire.c
    $<IF:$<BOOL:${WIN32}>,src/socket_win32.c,src/socket_posix.c>)
target_include_directories(shimmy_netudp PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(shimmy_netudp PUBLIC motech_net PRIVATE shimmy_monocypher shimmy_netudp_flags)
if(WIN32)
    target_compile_definitions(shimmy_netudp PRIVATE _WIN32_WINNT=0x0A00 WINVER=0x0A00)
    target_link_libraries(shimmy_netudp PRIVATE ws2_32 iphlpapi bcrypt)
endif()

if(SHIMMY_NETUDP_BUILD_TESTS)
    enable_testing()
    # The unit tests read the private seams. The link tests use real sockets on this machine.
    function(shimmy_netudp_test name)
        add_executable(netudp_${name} tests/${name}.c)
        target_include_directories(netudp_${name} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(netudp_${name} PRIVATE
            shimmy_netudp shimmy_monocypher shimmy_netudp_flags ${ARGN})
    endfunction()
    foreach(name test_cpace test_seal test_limit)
        shimmy_netudp_test(${name})
        add_test(NAME netudp_${name} COMMAND netudp_${name})
        set_tests_properties(netudp_${name} PROPERTIES TIMEOUT 30)
    endforeach()
    if(UNIX)
        shimmy_netudp_test(test_link motech_conformance)
        foreach(mode ipv4 ipv6 dual faults)
            add_test(NAME netudp_link_${mode} COMMAND netudp_test_link ${mode})
            set_tests_properties(netudp_link_${mode} PROPERTIES TIMEOUT 180)
        endforeach()
        shimmy_netudp_test(test_hostile)
        add_test(NAME netudp_test_hostile COMMAND netudp_test_hostile)
        set_tests_properties(netudp_test_hostile PROPERTIES TIMEOUT 180)
    endif()
endif()
