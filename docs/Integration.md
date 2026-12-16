<!-- SPDX-License-Identifier: MIT -->
# Integration

A port fills one `ShimmyGameDescriptor`, links the `shimmy` static library and ships two binaries:
the installer and the standalone game. [`examples/minimal_game`](../examples/minimal_game) holds
both.

## Descriptor

```c
#include "shimmy/shimmy.h"

static const char *const k_preserved[] = {"saves", "memcards", "mods", "settings.ini"};

static const ShimmyGameDescriptor game = {
    .id = "minimal-game",                 /* lowercase slug: folders, app ids, shortcuts */
    .title = "Minimal Game",
    .version = "0.1.0-unstable.1",
    .executable_name = "minimal_game",    /* defaults to id */
    .accent_rgb = 0x2563EBu,              /* brands the wizard, crash report and uninstaller */
    .media_label = "ROM or disc image",
    .media_filter = "*.z64;*.iso;*.bin;*.chd",
    .preserved_user_paths = k_preserved,  /* survive upgrades and Keep User Data */
    .preserved_user_path_count = 4,
    .validate_media = my_validate_media,
    .extract_media = my_extract_media,
    .install_binary = my_install_binary,
    .issue_url = "https://example.org/owner/minimal-game/issues/new", /* Report Issue, optional */
};
```

The installer calls `shimmy_run_gui(&game)`. The wizard validates the media, extracts it into a
stage folder, copies it in place while leaving preserved paths untouched, installs the clean game
binary, writes `version.txt` and registers the shortcuts.

Optional hooks: `extract_icon` reads an RGBA icon from the media, `register_shortcuts` and
`launch_game` replace the built in desktop helpers. `editions` lists multi-edition media subfolders.

## Game start order

The game binary runs the uninstaller and the crash reporter before the game itself. See
[Crash reporter](CrashReporter.md) for the full listing.

1. `shimmy_uninstall_main` handles `--uninstall`.
2. `shimmy_paths_resolve` picks Standard or Portable and the user data folders.
3. `shimmy_crash_helper_main` runs the pre-spawned crash helper copy.
4. `shimmy_crash_check_pending` shows the report from the last run.
5. `shimmy_crash_install` captures this run.

## Desktop shortcuts

Shortcuts launch the clean game binary with zero arguments and never ask for elevation.

- `shimmy_desktop_validate_clean_exec` takes a raw install path (spaces, `&`, apostrophes and UTF-8
  are fine) or one Desktop Entry quoted `Exec` argument. It refuses extra arguments, flags, field
  codes, unescaped quotes and control characters.
- `shimmy_desktop_format_exec` writes the matching `Exec` value.
- `shimmy_desktop_exec_to_path` decodes an `Exec` value back to the raw path.
- Windows writes `.lnk` files with empty arguments to the Desktop and the Start Menu Programs folder.
- Linux writes `applications/<id>.desktop`, `~/Desktop/<id>.desktop` and a 256 px hicolor icon.

## Android

Subclass `ShimmyInstallerActivity` and return one `ShimmyAndroidConfig`: game id, title, distinct
installer and game package ids, target version, accent color, media extensions, logo and template
APK assets, and the extractor callback. The installer needs no Gradle and no AndroidX. It writes a
16 KiB aligned APK and signs it locally with v2.

- Crash reports: `ShimmyCrash.install` and `ShimmyCrash.showPendingIfAny` in the game, with
  `ShimmyCrashReportActivity` declared in the game manifest template.
- Uninstall: subclass `ShimmyUninstallActivity` in the installer and name it in
  `@SHIMMY_UNINSTALL_ACTIVITY@`.

The manifest templates in [`android/templates`](../android/templates) list every placeholder.
