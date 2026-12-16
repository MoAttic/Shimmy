# Shimmy

A dead-simple installer and launcher wrapper for game preservation ports.

Plug in a game name, logo, accent color, and media extractor. Get one consistent setup and launch experience across Windows, Linux, and Android.

## What it gives every port

- **Unified 2-pane desktop wizard** on Windows (`.exe`) and Linux (`.run`) with zero external dialog dependencies (no Zenity).
- **Material 3 Android installer** (`.apk`) with dark card steps, adaptive icon generation, and clean package install.
- **Zero local compile:** extracts assets directly from user-supplied ROMs or disc images.
- **Clean binary separation:** installs the standalone game binary separate from the installer, with empty-argument Desktop and Start Menu shortcuts and zero UAC elevation on launch.
- **Safe in-place upgrades:** color-coded installed vs target version comparison while leaving saves, memory paks, and settings untouched.

## Integration

A game port fills one `ShimmyGameDescriptor` (title, package id, logo pixels, accent color, supported media extensions, and validate/extract callbacks) and links `shimmy`:

```c
#include "shimmy/shimmy.h"

static const ShimmyGameDescriptor game = {
    .id = "monkeywars",
    .title = "MonkeyWars",
    .version = "1.0.0",
    .accent_rgb = 0xF04820u,
    .media_filter = "*.z64;*.v64;*.n64;*.zip",
};
```

## Build and test

```sh
cmake -B build
cmake --build build
ctest --test-dir build --output-on-failure
```

## License

[MIT](LICENSE)
