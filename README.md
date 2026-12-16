<!-- SPDX-License-Identifier: MIT -->
# Shimmy

A dead-simple installer and launcher wrapper for game preservation ports.

Plug in a game name, icons, accent color, and media extractor. Get one consistent setup and launch experience across Windows, Linux, and Android.

## What it gives every port

- **Unified 2-pane desktop wizard** on Windows (Win32 `.exe`) and Linux (native Wayland `.run`, optional X11 plugin) with zero external dialog dependencies (no Zenity).
- **Pure Android SDK Material 3 DayNight installer** (zero Gradle, zero AndroidX) with 16 KiB aligned APK packaging and local v2 signing.
- **Zero local compile:** extracts assets directly from user-supplied ROMs or disc images (`ISO`, `BIN`, `CHD`, `Z64`, etc.), including multi-edition media.
- **Clean binary separation:** installs the standalone game binary separate from the installer, with argument-free Desktop and Menu shortcuts and zero UAC elevation.
- **Spec quoted shortcut targets:** `shimmy_desktop_validate_clean_exec` takes a raw install path (spaces, `&`, apostrophes, UTF-8) or one Desktop Entry quoted `Exec` argument, and refuses extra arguments, flags, field codes, unescaped quotes and control characters. `shimmy_desktop_format_exec` writes the matching `Exec` value and `shimmy_desktop_exec_to_path` decodes one back to the raw path.
- **Safe in-place upgrades and uninstalls:** color-coded installed vs target version comparison while leaving saves, memory cards, mods, and settings untouched.

## Quick integration

Fill one `ShimmyGameDescriptor` and link `shimmy` (see [`examples/minimal_game`](examples/minimal_game)):

```c
#include "shimmy/shimmy.h"

static const char *const k_preserved[] = {"saves", "memcards", "mods", "settings.ini"};

static const ShimmyGameDescriptor game = {
    .id = "minimal-game",
    .title = "Minimal Game",
    .version = "1.0.0",
    .executable_name = "minimal_game",
    .accent_rgb = 0x2563EBu,
    .media_label = "ROM or disc image",
    .media_filter = "*.z64;*.iso;*.bin;*.chd",
    .preserved_user_paths = k_preserved,
    .preserved_user_path_count = 4,
    .validate_media = my_validate_media,
    .extract_media = my_extract_media,
    .install_binary = my_install_binary
};
```

On Android, subclass `ShimmyInstallerActivity` and return one `ShimmyAndroidConfig` parameterized by game id, title, distinct installer/game package IDs, target version, accent color, media extensions, logo/template APK assets, and extractor callback.

## Linux display backends

The Linux wizard runs one display independent session on the `ShimmyLinuxBackend` vtable in
[`include/shimmy/linux_backend.h`](include/shimmy/linux_backend.h).

1. **Wayland** is built into `libshimmy` and is always tried first. It connects through `WAYLAND_DISPLAY`
   or the default `wayland-0` socket and draws the 2-pane RGBA frame into `wl_shm` buffers on an
   `xdg-shell` toplevel. Pointer and keyboard come from `wl_seat` with `xkbcommon` text input.
2. **X11** is the optional plugin `shimmy_backend_x11.so` (`-DSHIMMY_LINUX_X11_PLUGIN=ON`, the default).
   The core loads it with `dlopen` from beside the installer binary only after Wayland fails.
   The core binary links no X11 library, so it runs on systems with zero X11 libraries installed.

When neither backend starts, the installer exits 1 and prints each cause with its fix.
The Browse buttons open the desktop file chooser through `xdg-desktop-portal` (libdbus-1 is loaded at run
time) and fall back to the built in picker when no portal answers.

Linux build dependencies: `pkg-config libwayland-dev wayland-protocols libxkbcommon-dev libdbus-1-dev`,
plus `libx11-dev` for the X11 plugin. `shimmy_add_run_bundle(... PLUGINS shimmy_backend_x11)` packs the
plugin beside the installer in a `.run` bundle.

## Build and test

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

Wayland only build with no X11 plugin:

```sh
cmake -B build-wayland -DCMAKE_BUILD_TYPE=Release -DSHIMMY_LINUX_X11_PLUGIN=OFF
cmake --build build-wayland --parallel
ctest --test-dir build-wayland --output-on-failure
```

Cross-compile Windows `x86_64` from Linux:

```sh
cmake -B build-mingw -DCMAKE_TOOLCHAIN_FILE=cmake/Toolchain-mingw64.cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build-mingw --parallel
```

## License

[MIT](LICENSE)
