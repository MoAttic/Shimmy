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

| Option | Default | Effect |
|---|---|---|
| `SHIMMY_BUILD_GUI` | ON | Wizard and dialogs. OFF keeps the engines and prints instead of drawing. |
| `SHIMMY_LINUX_X11_PLUGIN` | ON | Builds `shimmy_backend_x11.so` |
| `SHIMMY_ENABLE_FREETYPE` | ON | Anti-aliased text when FreeType and Fontconfig are found |
| `SHIMMY_BUILD_EXAMPLES` | ON | `minimal_game`, `minimal_installer` and the `.run` bundle |
| `SHIMMY_BUILD_ANDROID_TESTS` | ON | Pure JVM tests when `javac` and `java` are found |

## Tests

| Test | Covers |
|---|---|
| `test_shimmy_paths` | Standard and Portable detection and every OS location |
| `test_shimmy_crash` | Record composition and parsing, report text, issue links, bundles, the headless flag, real `SIGSEGV` and `abort` crashes, handler chaining and the pre-spawned helper |
| `test_shimmy_uninstall` | Keep User Data and Remove Everything for both modes, refusals, symlinks, command line |
| `test_shimmy_dialog` | Crash and uninstall dialog buttons, the RGBA layout, and the Linux session on a scripted backend |
| `test_shimmy_android_jvm` | Android helpers, crash record handoff and the Android uninstall plan |

Every engine test writes only under `<build>/test-scratch`.
