cmake_minimum_required(VERSION 3.16)
project(Shimmy VERSION 0.1.0 LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

add_library(shimmy STATIC
    src/shimmy_version.c
)
target_include_directories(shimmy PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)
if(NOT MSVC)
    target_compile_options(shimmy PRIVATE -Wall -Wextra -Werror)
endif()

include(CTest)
if(BUILD_TESTING)
    add_executable(test_shimmy_version tests/test_shimmy_version.c)
    target_link_libraries(test_shimmy_version PRIVATE shimmy)
    if(NOT MSVC)
        target_compile_options(test_shimmy_version PRIVATE -Wall -Wextra -Werror)
    endif()
    add_test(NAME shimmy_version COMMAND test_shimmy_version)
endif()
