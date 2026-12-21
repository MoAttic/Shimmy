# First Run Contract

A game calls `shimmy_firstrun_ensure` before it boots. The header is `include/shimmy/firstrun.h`. The source is `src/shimmy_firstrun.c`.

## Result

The call returns a folder the game can boot from. It extracts the game media first when the assets are missing.

- `SHIMMY_FIRSTRUN_READY`: assets were already extracted.
- `SHIMMY_FIRSTRUN_EXTRACTED`: media was found and extracted.
- `SHIMMY_FIRSTRUN_WIZARD`: the wizard extracted the assets. `result.launch` says whether to boot.
- `SHIMMY_FIRSTRUN_NO_MEDIA`: no media was found, and no display or wizard was available.
- `SHIMMY_FIRSTRUN_CANCELLED`: the wizard opened and closed without extracting.
- `SHIMMY_FIRSTRUN_ERROR`: `result.err` holds the cause.

## Target root

- `shimmy_paths_resolve` picks the root.
- A `portable.txt` beside the binary makes the executable folder the root.
- Otherwise the root is the per-user data folder (AppData or XDG).
- `RECOMPLAUNCHER_DATA` or `user_dir_override` moves the root.

## Media search order

The search runs when `opts->ready` answers false.

1. `opts->media_path`, an explicit media file.
2. The environment variable named by `opts->media_env`.
3. A scan of the root and `opts->extra_scan_dirs` for the first file, in name order, that matches `desc->media_filter` and passes `desc->validate_media`.
4. The in place first run wizard when a display exists.

- A portable root is the executable folder, so a disc dropped beside the binary is found.
- A standard install MUST NOT scan the binary folder.

## Game callbacks

- `ready` is required. It answers true when the root holds usable assets and writes the boot folder.
- The game decides what usable means.
- `gui_runner` MAY be `NULL`. The default is `shimmy_run_gui`.
- `display` MAY force the display check to yes or no.

## Extraction

- Extraction stages beside the target.
- The finished folder is swapped in as `packs/<edition_key>`.
- A failed run MUST NOT damage an earlier install.
- A replaced pack leaves no old file behind.
- `user/` MUST NOT be touched.

## Manifest

- `install-manifest.json` records each pack. See [InstallManifest](InstallManifest).
- A pack at the build's `pack_schema_version` that `ready` accepts boots with no wizard.
- A schema bump or a missing pack extracts again or opens the wizard.
- A root with no manifest is judged by `ready` alone.

## Force

`media_force` extracts `opts->media_path` even when assets are ready.
