# SPDX-License-Identifier: MIT
# The tests that configure and build a small project of its own with the helpers of cmake/. CMakeLists.txt includes
# this file in a native build of Shimmy alone. A test whose compiler or packages are not on the machine is left
# out, and the configure says so.
#   SHIMMY_TEST_ANDROID_NDK     the NDK of the Android test, by default the one of ANDROID_NDK_HOME
#   SHIMMY_TEST_ARM64_SYSROOT   folder with the unpacked arm64 packages, when the machine has none installed

# shimmy_add_project_test(<name> <folder> <passes with> [TARGET <target>] [RUN <program>] [OPTIONS <-Dname=value>...])
function(shimmy_add_project_test name folder passes_with)
    cmake_parse_arguments(PARSE_ARGV 3 arg "" "TARGET;RUN" "OPTIONS")
    set(command "${CMAKE_CTEST_COMMAND}" --build-and-test
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/${folder}" "${SHIMMY_TEST_SCRATCH}/${name}"
        --build-generator "${CMAKE_GENERATOR}" --build-makeprogram "${CMAKE_MAKE_PROGRAM}")
    if(arg_TARGET)
        list(APPEND command --build-target ${arg_TARGET})
    endif()
    list(APPEND command --build-options -DCMAKE_BUILD_TYPE=Release ${arg_OPTIONS})
    if(arg_RUN)
        list(APPEND command --test-command ${arg_RUN})
    endif()
    add_test(NAME ${name} COMMAND ${command})
    # A compiler beside a unit test would push that one over its tenth of a second.
    set_tests_properties(${name} PROPERTIES LABELS integration RUN_SERIAL TRUE
        PASS_REGULAR_EXPRESSION "${passes_with}")
endfunction()

# The descriptor heap patch, a pin that changed the code, and the driver without the patch, which the fake device
# must catch or it proves nothing.
set(shimmy_native "-DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}")
shimmy_add_project_test(test_shimmy_sdl3_d3d12 sdl3_d3d12 "8 cases passed"
    TARGET test_sdl3_d3d12 RUN test_sdl3_d3d12 OPTIONS ${shimmy_native})
shimmy_add_project_test(test_shimmy_sdl3_d3d12_drift sdl3_d3d12 "descriptor[ \n]+code[ \n]+changed"
    OPTIONS ${shimmy_native} -DSHIMMY_FIXTURE_CASE=drift)
shimmy_add_project_test(test_shimmy_sdl3_d3d12_unpatched sdl3_d3d12 "written past the end of its heap"
    TARGET test_sdl3_d3d12 RUN test_sdl3_d3d12 OPTIONS ${shimmy_native} -DSHIMMY_FIXTURE_CASE=unpatched)

shimmy_find_llvm_tool(shimmy_test_clang clang)
shimmy_find_llvm_tool(shimmy_test_lld ld.lld)
if(NOT shimmy_test_clang OR NOT shimmy_test_lld)
    message(STATUS "No Clang and lld ${SHIMMY_LLVM_MAJOR}, so the build helper and toolchain tests do not run")
    return()
endif()
set(shimmy_llvm "-DSHIMMY_LLVM_MAJOR=${SHIMMY_LLVM_MAJOR}" "-DSHIMMY_LLVM_BIN_DIR=${SHIMMY_LLVM_BIN_DIR}")
set(shimmy_helper_options ${shimmy_llvm} "-DCMAKE_C_COMPILER=${shimmy_test_clang}" -DSHIMMY_LINKER=lld)
shimmy_add_project_test(test_shimmy_build_helpers build_helpers "test_build_helpers: passed"
    TARGET test_build_helpers RUN test_build_helpers OPTIONS ${shimmy_helper_options})
foreach(shimmy_refusal "broken-tool:broken does not build" "no-lld:no[ \n]+ld.lld[ \n]+of"
                       "wrong-clang:builds[ \n]+only[ \n]+with[ \n]+Clang[ \n]+99")
    string(REGEX MATCH "^([^:]+):(.*)$" shimmy_refusal "${shimmy_refusal}")
    set(shimmy_case "${CMAKE_MATCH_1}")
    shimmy_add_project_test(test_shimmy_build_helpers_${shimmy_case} build_helpers "${CMAKE_MATCH_2}"
        OPTIONS ${shimmy_helper_options} -DSHIMMY_FIXTURE_CASE=${shimmy_case})
endforeach()

# What a toolchain file refuses, read on its own.
function(shimmy_add_toolchain_refusal name toolchain passes_with)
    add_test(NAME test_shimmy_toolchain_${name} COMMAND "${CMAKE_COMMAND}" ${shimmy_llvm} ${ARGN}
        -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/toolchains/${toolchain}.cmake")
    set_tests_properties(test_shimmy_toolchain_${name} PROPERTIES LABELS integration
        PASS_REGULAR_EXPRESSION "${passes_with}")
endfunction()
shimmy_add_toolchain_refusal(no_llvm linux-arm64 "No[ \n]+clang[ \n]+of[ \n]+LLVM"
    "-DSHIMMY_LLVM_BIN_DIR=${SHIMMY_TEST_SCRATCH}/none")
shimmy_add_toolchain_refusal(no_triple mingw-w64-posix "is[ \n]+a[ \n]+part[ \n]+of")
shimmy_add_toolchain_refusal(no_mingw_headers mingw-w64-x86_64 "holds[ \n]+no[ \n]+C\\+\\+[ \n]+headers"
    "-DSHIMMY_MINGW_GCC_DIR=${SHIMMY_TEST_SCRATCH}/none")
shimmy_add_toolchain_refusal(no_ndk android-ndk "No[ \n]+Android[ \n]+NDK"
    "-DANDROID_NDK=${SHIMMY_TEST_SCRATCH}/none")

# A program and a shared library for every target the machine holds the packages of.
function(shimmy_add_toolchain_test name toolchain machine)
    shimmy_add_project_test(test_shimmy_toolchain_${name} toolchains
        "probe[.a-z]* is good.*(lib)?probe_shared[.a-z]* is good|(lib)?probe_shared[.a-z]* is good.*probe[.a-z]* is good"
        OPTIONS ${shimmy_llvm} "-DCMAKE_TOOLCHAIN_FILE=${CMAKE_CURRENT_SOURCE_DIR}/cmake/toolchains/${toolchain}.cmake"
            -DSHIMMY_THIN_LTO=ON "-DSHIMMY_PROBE_MACHINE=${machine}" ${ARGN})
endfunction()
foreach(shimmy_target "x86_64:AMD64" "i686:I386")
    string(REPLACE ":" ";" shimmy_target "${shimmy_target}")
    list(GET shimmy_target 0 shimmy_cpu)
    list(GET shimmy_target 1 shimmy_machine)
    file(GLOB shimmy_mingw "/usr/lib/gcc/${shimmy_cpu}-w64-mingw32/*-posix/include/c++")
    if(shimmy_mingw)
        shimmy_add_toolchain_test(mingw_${shimmy_cpu} mingw-w64-${shimmy_cpu} ${shimmy_machine})
    else()
        message(STATUS "No posix threads mingw gcc for ${shimmy_cpu}, so its toolchain test does not run")
    endif()
endforeach()

set(SHIMMY_TEST_ANDROID_NDK "$ENV{ANDROID_NDK_HOME}" CACHE PATH "Android NDK of the toolchain test")
if(SHIMMY_TEST_ANDROID_NDK)
    foreach(shimmy_target "arm64-v8a:AARCH64" "armeabi-v7a:ARM" "x86_64:X86_64" "x86:386")
        string(REPLACE ":" ";" shimmy_target "${shimmy_target}")
        list(GET shimmy_target 0 shimmy_abi)
        list(GET shimmy_target 1 shimmy_machine)
        shimmy_add_toolchain_test(android_${shimmy_abi} android-ndk ${shimmy_machine} -DANDROID_ABI=${shimmy_abi}
            "-DANDROID_NDK=${SHIMMY_TEST_ANDROID_NDK}" -DSHIMMY_PROBE_ALIGN=16384)
    endforeach()
else()
    message(STATUS "No Android NDK, so its toolchain test does not run")
endif()

set(SHIMMY_TEST_ARM64_SYSROOT "" CACHE PATH "Unpacked arm64 packages of the toolchain test")
if(SHIMMY_TEST_ARM64_SYSROOT OR EXISTS /usr/lib/aarch64-linux-gnu/crt1.o)
    shimmy_add_toolchain_test(linux_arm64 linux-arm64 AARCH64 "-DSHIMMY_ARM64_SYSROOT=${SHIMMY_TEST_ARM64_SYSROOT}")
else()
    message(STATUS "No arm64 packages, so the Linux arm64 toolchain test does not run")
endif()
