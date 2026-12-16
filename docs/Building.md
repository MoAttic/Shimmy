<!-- SPDX-License-Identifier: MIT -->
# Building

## Linux

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

Wayland only, with no X11 plugin:

```sh
cmake -B build-wayland -DCMAKE_BUILD_TYPE=Release -DSHIMMY_LINUX_X11_PLUGIN=OFF
cmake --build build-wayland --parallel
ctest --test-dir build-wayland --output-on-failure
```

## Windows

Cross-compile `x86_64` from Linux with MinGW-w64:

```sh
cmake -B build-mingw -DCMAKE_TOOLCHAIN_FILE=cmake/Toolchain-mingw64.cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build-mingw --parallel
```

Or build natively with MSVC:

```sh
cmake -B build-win -DSHIMMY_BUILD_ANDROID_TESTS=OFF
cmake --build build-win --config Release --parallel
ctest --test-dir build-win -C Release --output-on-failure
```

## Options

- `SHIMMY_BUILD_GUI` (default `ON`): builds wizard and dialogs. `OFF` keeps the engines and prints instead of drawing.
- `SHIMMY_LINUX_X11_PLUGIN` (default `ON`): builds `shimmy_backend_x11.so`.
- `SHIMMY_ENABLE_FREETYPE` (default `ON`): uses FreeType and Fontconfig for anti-aliased text when found.
- `SHIMMY_BUILD_EXAMPLES` (default `ON`): builds `minimal_game`, `minimal_installer`, and the `.run` bundle.
- `SHIMMY_BUILD_ANDROID_TESTS` (default `ON`): builds pure JVM tests when `javac` and `java` are found.

## Tests

- `test_shimmy_paths`: Standard and Portable detection and every OS location.
- `test_shimmy_crash`: record composition and parsing, report text, issue links, bundles, explicit headless flag, real `SIGSEGV` and `abort` crashes, handler chaining, and pre-spawned helper.
- `test_shimmy_uninstall`: Keep User Data and Remove Everything for both modes, safety refusals, symlinks, and CLI flags.
- `test_shimmy_dialog`: crash and uninstall dialog buttons, RGBA layout, and Linux session on a scripted backend.
- `test_shimmy_android_jvm`: Android helpers, crash record handoff, and Android uninstall plan.

Every engine test writes only under `<build>/test-scratch`.
