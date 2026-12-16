<!-- SPDX-License-Identifier: MIT -->
# Shimmy

A small installer, uninstaller and crash reporter kit for game preservation ports.

Fill in one `ShimmyGameDescriptor` with a name, icons, an accent color and a media extractor. Every port then gets the same setup, launch, crash report and uninstall flow on Windows, Linux and Android.

## Install modes

| | Standard | Portable |
|---|---|---|
| How | Guided setup wizard | Extract the archive anywhere |
| Marker | `version.txt` in the install folder | `portable.txt` beside the game binary |
| User data | Per-user OS folders | `user/` beside the game binary |
| Shortcuts | Desktop and menu, argument free | None |
| Upgrades | In place, user data kept | Extract over the old copy |
| Elevation | Never | Never |

Details: [docs/InstallModes.md](docs/InstallModes.md).

## What every port gets

- **Installer.** A 2-pane wizard on Win32 and native Wayland (with an optional X11 plugin), and a Material 3 DayNight Activity on Android. Assets come straight from the player's own ROM or disc image.
- **Uninstaller.** The same engine on every platform. Players choose **Keep User Data** or **Remove Everything**. Silent mode serves scripts: `game --uninstall --silent --keep-user-data`.
- **Crash reporter.** Capture is async-signal-safe and never shows UI while the game is crashing. The report opens on the next start or in a pre-spawned helper. It offers **Copy Report**, **Open Folder** and **Report Issue**.

## In action

<!-- One 3x3 matrix image goes here: installer, crash report and uninstaller on Windows, Linux and Android.
![Shimmy installer, crash report and uninstaller on Windows, Linux and Android](docs/assets/shimmy-matrix.png)
-->

## Quick start

```c
#include "shimmy/shimmy.h"

static const ShimmyGameDescriptor game = {
    .id = "minimal-game",
    .title = "Minimal Game",
    .version = "1.0.0",
    .accent_rgb = 0x2563EBu,
    .issue_url = "https://example.org/owner/minimal-game/issues/new",
    /* media, preserved paths and callbacks: see docs/Integration.md */
};
```

[`examples/minimal_game`](examples/minimal_game) shows the installer and the game start order.

## Documentation

- [Integration](docs/Integration.md): descriptor, desktop and Android setup, start order
- [Install modes](docs/InstallModes.md): Standard and Portable paths
- [Crash reporter](docs/CrashReporter.md): capture, bundles, dialog, headless flag
- [Uninstaller](docs/Uninstaller.md): plans, choices, command line
- [Linux backends](docs/Backends.md): Wayland, X11 plugin, portal, clipboard
- [Building](docs/Building.md): build, test, cross-compile

## License

[MIT](LICENSE)
