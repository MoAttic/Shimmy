# Toolchains

One LLVM release builds Linux, Windows and Android. A port pins the kit and takes these files from it.

## Toolchain files

| File in `cmake/toolchains` | Target | Takes from the machine |
| --- | --- | --- |
| `mingw-w64-x86_64.cmake` | 64-bit Windows | `g++-mingw-w64-x86-64-posix` |
| `mingw-w64-i686.cmake` | 32-bit Windows | `g++-mingw-w64-i686-posix` |
| `android-ndk.cmake` | Android | an unpacked NDK |
| `linux-arm64.cmake` | 64-bit ARM Linux | the arm64 packages, installed or unpacked |

- Each one needs `clang`, `lld` and `llvm` of release 23 and CMake 3.25.
- `SHIMMY_LLVM_MAJOR` names another release. `SHIMMY_LLVM_BIN_DIR` names the only folder to take it from.
- A program of another release stops the configure. No file falls back to GCC or to the Clang of the NDK.
- `shimmy_require_clang()` from `cmake/ShimmyLlvm.cmake` refuses a native build with another compiler.

## Windows

- Programs and DLLs link the posix threads runtime statically. They need no `libstdc++`, `libgcc` or `libwinpthread` DLL.
- `SHIMMY_MINGW_GCC_DIR` names the gcc folder of the runtime. The default is the newest `/usr/lib/gcc/<triple>/*-posix`.

## Android

- `ANDROID_NDK` or the environment variable `ANDROID_NDK_HOME` names the NDK.
- `SHIMMY_ANDROID_NDK_REVISION` is the revision it must have, `29.0.14206865` by default.
- `ANDROID_ABI` is `arm64-v8a`, `ANDROID_PLATFORM` is `android-26` and `ANDROID_STL` is `c++_static` by default.
- `ANDROID_ARM_MODE` is `thumb` by default. A game that decodes its own ARM instructions passes `arm`.
- Every loaded segment is aligned to 16 KiB.
- No compile flag names the build tree, so a compiler cache shares objects between trees.

## Linux on ARM

- `SHIMMY_ARM64_SYSROOT` names a folder with the unpacked Debian arm64 packages and a link from `lib` to `usr/lib`.
- `SHIMMY_ARM64_CPU` is the slowest processor the build runs on, `cortex-a53` by default.
- `pkg-config` answers for the arm64 packages alone.

## Build helpers

- `shimmy_linker_global()` and `shimmy_thin_lto(<target>...)` from `cmake/ShimmyLinker.cmake`. See [LeanBuilds](LeanBuilds).
- `shimmy_host_tool(<out> NAME <name> SOURCES <file>...)` from `cmake/ShimmyHostTool.cmake` builds a C program for the build machine.
- `shimmy_patch_sdl3_d3d12(TARGET <sdl> SOURCE_DIR <dir>)` from `cmake/ShimmySdl3D3d12.cmake` keeps the descriptor writes of SDL3 inside their heap.
- `shimmy_map_source_paths(<name>)` from `cmake/ShimmySourceMaps.cmake` keeps the folders of the build machine out of a program.
- `shimmy_answers_begin` and `shimmy_answers_end` from `cmake/ShimmyConfigureAnswers.cmake` keep the configure answers of a pinned dependency.
- `shimmy_check_win32_manifest(TARGET <exe> VERSION <version>)` from `cmake/ShimmyDesktopBundle.cmake` checks the linked manifest and icon.

## Tests

- `ctest` cross builds a program and a shared library for each target whose packages are on the machine.
- `SHIMMY_TEST_ANDROID_NDK` and `SHIMMY_TEST_ARM64_SYSROOT` name the NDK and the arm64 packages for it.
