<!-- SPDX-License-Identifier: MIT -->
# Uninstaller

`include/shimmy/uninstall.h` removes a Standard or Portable install with one engine, one dialog
and one command line.

## Choices

- **Keep User Data.** Removes game files in the install folder plus desktop and menu shortcuts and menu icon. Keeps `preserved_user_paths`, portable `user/`, standard per-user data, and standard crash reports.
- **Remove Everything.** Removes game files, `preserved_user_paths`, portable `user/`, standard per-user data, standard crash reports, and all shortcuts and menu icons.

A Portable plan never touches anything outside its own folder, even when the OS profile holds a
shortcut with the same game id.

## Safety

`shimmy_uninstall_plan` refuses an install folder that is:

- relative, a drive or file system root,
- the home folder, the XDG data base folder or `LOCALAPPDATA` itself,
- missing `version.txt`, `portable.txt` and the game binary.

Removal never follows a symbolic link or a Windows reparse point. Every item is tried, so one
locked file never strands the rest. The result counts removed, kept and failed paths and names the
first failure.

## Command line

```
game --uninstall                                   dialog
game --uninstall --keep-user-data                  dialog with that choice offered
game --uninstall --silent --keep-user-data         no window
game --uninstall --silent --remove-everything      no window
game --uninstall --install-dir <folder> ...        another install folder
```

`--silent` needs an explicit choice. Unknown flags are refused by name. Exit codes: 0 success or
cancel, 1 failure, 2 bad command line. `shimmy_uninstall_main` answers -1 when `--uninstall` is
absent, so the game starts normally.

Windows cannot delete a running executable. When the uninstaller runs from inside the install
folder, it starts a copy of itself from the temp folder with the same choices and exits. The OS
temp cleanup removes that copy.

## Dialog

The dialog shows the mode, the folder and the plan path by path, and updates the plan when the
player switches choice. Uninstall runs on a worker thread. The window shows the result and offers
Close.

## Android

Android always runs Standard mode. `ShimmyUninstallActivity` lives in the installer app:

- It removes installer side files (staged media, built APKs, and the signing key with Remove
  Everything).
- It starts the system uninstaller for the game package. The game manifest sets
  `android:hasFragileUserData="true"`, so the system dialog offers Keep app data. The Activity tells
  the player to tick it for Keep User Data and to leave it clear for Remove Everything.

Declare a subclass in the installer manifest through `@SHIMMY_UNINSTALL_ACTIVITY@`. The template
already requests `REQUEST_DELETE_PACKAGES`.

## API

- `shimmy_uninstall_plan(desc, &paths, choice, &env, &plan, err, cap)`: builds and validates an uninstall plan.
- `shimmy_uninstall_format_plan(&plan, out, cap)`: formats a plan as readable lines.
- `shimmy_uninstall_execute(&plan, &result)`: carries out a validated plan.
- `shimmy_uninstall_parse_args(argc, argv, &args, err, cap)`: parses `--uninstall` command line flags.
- `shimmy_uninstall_main(desc, argc, argv)`: command line entry point.
- `shimmy_uninstall_run_gui(desc, &paths)`: runs the interactive dialog for a resolved install.
