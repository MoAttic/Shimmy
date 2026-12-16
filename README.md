<!-- SPDX-License-Identifier: MIT -->
# Shimmy

A dead-simple installer and launcher wrapper for game preservation ports.

Plug in a game name, icons, accent color, and media extractor. Get one consistent setup and launch experience across Windows, Linux, and Android.

## What it gives every port

- **Unified 2-pane desktop wizard** on Windows (Win32 `.exe`) and Linux (native X11 `.run`) with zero external dialog dependencies (no Zenity).
- **Pure Android SDK Material 3 DayNight installer** (zero Gradle, zero AndroidX) with 16 KiB aligned APK packaging and local v2 signing.
- **Zero local compile:** extracts assets directly from user-supplied ROMs or disc images (`ISO`, `BIN`, `CHD`, `Z64`, etc.), including multi-edition media.
- **Clean binary separation:** installs the standalone game binary separate from the installer, with argument-free Desktop and Menu shortcuts and zero UAC elevation.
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

## Build and test

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

Cross-compile Windows `x86_64` from Linux:

```sh
cmake -B build-mingw -DCMAKE_TOOLCHAIN_FILE=cmake/Toolchain-mingw64.cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build-mingw --parallel
```

## License

[MIT](LICENSE)
