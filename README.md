<!-- SPDX-License-Identifier: MIT -->
# Shimmy

Installer, uninstaller, and crash reporter library for game preservation ports on Windows, Linux, and Android.

Each port provides one `ShimmyGameDescriptor` (identifier, title, version, icons, accent color, issue tracker URL, and media extractor) and shares the same setup, launch, crash report, and uninstall flows.

## Install modes

- **Standard.** Guided setup wizard using `version.txt` in the install folder, per-user OS data folders, argument-free desktop and menu shortcuts, in-place upgrades that keep user data, and zero elevation.
- **Portable.** Extract an archive anywhere with `portable.txt` beside the binary. User data and crash reports stay in `user/` beside the binary with no shortcuts, no OS profile footprint, and zero elevation.

Details: [docs/InstallModes.md](docs/InstallModes.md).

## Components

- **Installer.** Two-pane native wizard on Win32 and Wayland (with an optional X11 plugin), plus a Material 3 DayNight Activity on Android. Assets extract directly from the player's own ROM or disc image.
- **Uninstaller.** Shared plan and dialog engine offering Keep User Data or Remove Everything, plus scripted execution via `game --uninstall --silent --keep-user-data`.
- **Crash reporter.** Async-signal-safe capture that never opens UI inside a crashing process. Reports display on next start or from a pre-spawned helper with Copy Report, Open Folder, and Report Issue actions.

<!-- Pending 3x3 matrix image (installer, crash report, uninstaller across Windows, Linux, Android):
![Shimmy installer, crash report and uninstaller on Windows, Linux and Android](docs/assets/shimmy-matrix.png)
-->

## Usage

```c
#include "shimmy/shimmy.h"

static const ShimmyGameDescriptor game = {
    .id = "minimal-game",
    .title = "Minimal Game",
    .version = "0.1.0-unstable.1",
    .accent_rgb = 0x2563EBu,
    .issue_url = "https://example.org/owner/minimal-game/issues/new",
    /* media, preserved paths and callbacks: see docs/Integration.md */
};
```

See [`examples/minimal_game`](examples/minimal_game) for a complete installer and startup example.

## Documentation

- [Integration](docs/Integration.md): descriptor, desktop and Android setup, start order
- [Install modes](docs/InstallModes.md): Standard and Portable paths
- [Crash reporter](docs/CrashReporter.md): capture, bundles, dialog, headless flag
- [Uninstaller](docs/Uninstaller.md): plans, choices, command line
- [Linux backends](docs/Backends.md): Wayland, X11 plugin, portal, clipboard
- [Building](docs/Building.md): build, test, cross-compile

## License

[MIT](LICENSE)
