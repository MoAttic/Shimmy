<p align="center"><a href="https://ko-fi.com/moalawi"><img src="https://img.shields.io/badge/Support%20me%20on%20Ko--fi-f57873?style=for-the-badge&logo=ko-fi&logoColor=white" alt="Support me on Ko-fi"></a></p>

<!-- SPDX-License-Identifier: MIT -->
# Shimmy

Native installer, uninstaller, and crash reporter library for game ports on Windows, Linux, and Android.

![Installer, uninstaller, and crash report across Windows, Linux, and Android](assets/shimmy-matrix.png)

- **Install modes**: Standard (guided wizard, `version.txt`, per-user data, shortcuts) and Portable (`portable.txt` beside binary, `user/` data, no shortcuts). Never elevates.
- **Uninstaller**: `game --uninstall` GUI or `--silent` (`--keep-user-data` / `--remove-everything`).
- **Crash reporter**: async-signal-safe capture, shown on next start or via pre-spawned helper.
- **Multi-media**: set `multi_media` and Select Media keeps a list of up to 16 validated discs or ROMs with Add and Clear. `extract_media_set` extracts them in one call.
- **Android**: a port ships no Java. It writes plain C extractor callbacks with [`shimmy/android_jni.h`](include/shimmy/android_jni.h) and packages with [`cmake/ShimmyAndroidApk.cmake`](cmake/ShimmyAndroidApk.cmake), which writes `shimmy-installer.properties` and `shimmy-game.properties` for the stock installer, uninstaller, launcher, NativeActivity and SDL3 Activities.

## Port installer

A port supplies only its descriptor (media validation, extraction, brand assets). Its installer `main()` is one call:

```c
int main(int argc, char **argv) { return shimmy_installer_main(&game, argc, argv); }
```

Packaging needs no `.rc`, `.manifest` or archive script in the port:

```cmake
shimmy_add_win32_manifest_and_icon(TARGET game_installer TITLE "Game Setup" VERSION 1.0.0 ICON_ICO game.ico)
shimmy_add_portable_archive(TARGET game_portable OUTPUT game-1.0.0-linux-portable.tar.gz FORMAT tar.gz FILES game)
```

## Build

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

API headers live in [`include/shimmy`](include/shimmy). Full example in [`examples/minimal_game`](examples/minimal_game). Licensed under [MIT](LICENSE).
