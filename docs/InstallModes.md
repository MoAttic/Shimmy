<!-- SPDX-License-Identifier: MIT -->
# Install modes

Shimmy supports two install modes. Both run the same game binary. The mode is read from the file
system next to that binary. No environment variable and no build flag selects it.

## Standard: guided setup

The setup wizard extracts assets from the player's media and installs the game.

- **Install folder.** `%LOCALAPPDATA%\Programs\<id>` on Windows and `$XDG_DATA_HOME/<id>` (or
  `~/.local/share/<id>`) on Linux. The player may pick another folder. No folder ever needs elevation.
- **Marker.** `version.txt` in the install folder holds the installed version. The wizard reads it
  to offer an in-place upgrade and colors the installed vs target versions.
- **Shortcuts.** Desktop and menu shortcuts with zero arguments (`.lnk` on Windows, `.desktop` and a
  hicolor icon on Linux).
- **User data.** `ShimmyPaths.user_dir` is `%LOCALAPPDATA%\<id>` on Windows and
  `$XDG_DATA_HOME/<id>` on Linux. Paths in `preserved_user_paths` inside the install folder survive
  upgrades and Keep User Data uninstalls.
- **Crash reports.** `%LOCALAPPDATA%\<id>\crashes` on Windows and `$XDG_STATE_HOME/<id>/crashes`
  (or `~/.local/state/<id>/crashes`) on Linux.
- **Uninstall.** `game --uninstall` opens the uninstaller. See [Uninstaller](Uninstaller.md).

Android always runs Standard mode. The game is its own package and its data lives in that
package's private storage.

## Portable: manual archive

The player extracts a release archive anywhere, such as a USB stick, and runs the game binary.

- **Marker.** A file named `portable.txt` beside the game binary. Packagers write it with
  `shimmy_paths_write_portable_marker(dir, err, cap)` when they build the archive.
- **User data.** Everything the game writes stays in `user/` beside the binary.
  `ShimmyPaths.user_dir` is `<folder>/user` and `ShimmyPaths.crash_dir` is `<folder>/user/crashes`.
- **No footprint.** No shortcut, no registry entry, no OS profile folder, no elevation.
- **Upgrade.** Extract the new archive over the old folder. `user/` is never in an archive, so it
  stays.
- **Uninstall.** Delete the folder, or run `game --uninstall`. It touches only that folder. Keep User
  Data leaves `user/` and the preserved paths in place.

## Resolving paths

```c
#include "shimmy/paths.h"

ShimmyPaths paths;
char err[512];
if (!shimmy_paths_resolve(&game, &paths, err, sizeof err) || !shimmy_paths_ensure(&paths, err, sizeof err))
    fail(err);
/* paths.mode, paths.install_dir, paths.user_dir, paths.crash_dir */
```

`shimmy_paths_resolve` reads the running binary's folder and the process environment.
`shimmy_paths_resolve_with` takes the folder and a `ShimmyPathEnv` by hand, which is how the tests
cover every OS location without touching the real profile.

- `shimmy_paths_detect_mode(dir)`: returns `PORTABLE` when `dir/portable.txt` is a regular file.
- `shimmy_paths_resolve(desc, &paths, err, cap)`: resolves paths for the running binary.
- `shimmy_paths_resolve_with(desc, dir, &env, &paths, err, cap)`: resolves paths using explicit locations.
- `shimmy_paths_ensure(&paths, err, cap)`: creates `user_dir` and `crash_dir`.
- `shimmy_paths_binary_dir(out, cap)`: returns the folder of the running executable.
- `shimmy_paths_write_portable_marker(dir, err, cap)`: writes `portable.txt` for a portable archive.

Relative `XDG_*` values are ignored, as the XDG Base Directory specification requires.
