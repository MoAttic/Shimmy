# Install manifest

Every install MUST keep one `install-manifest.json` at its root. The Installer folder, the Portable
Archive folder and the Android app data folder share the same contract. The module is
`include/shimmy/manifest.h` and `src/shimmy_manifest.c`.

## The three buckets

1. Binary and metadata. The game executable, its icons, `version.txt`, `portable.txt` and
   `install-manifest.json`. An update replaces these and nothing else.
2. Extracted packs. `packs/<edition_key>/` holds what was extracted from the player's media. A game
   without an edition table uses the key `default`. Each pack is tracked with its `edition_key`,
   the `media_sha256`, the `pack_schema_version` and `owned_files`, the exact files it owns.
3. Sacred user data. `user/` and the descriptor's preserved paths: saves, memory cards, Controller
   Paks, settings and `mods/`. No install, update, reinstall, edition change or Clean Reinstall
   creates, changes or deletes a file here.

## The file

```
{
  "manifest_format": 1,
  "game_id": "examplegame",
  "version": "1.2.0",
  "portable": false,
  "binary": ["examplegame", "version.txt"],
  "packs": [
    {
      "edition_key": "us",
      "media_sha256": "<64 hex digits>",
      "pack_schema_version": 2,
      "owned_files": ["packs/us/boot.dat"]
    }
  ]
}
```

The file is written to a temporary name and renamed, and the same input gives the same bytes.
Unknown fields are skipped. A newer `manifest_format` is refused instead of overwritten.

## pack_schema_version

A game sets `pack_schema_version` on its descriptor (0 means 1). Raise it when a release changes
what `extract_media` writes. A release that only changes code keeps it. Android sets
`packSchemaVersion` in its config, or `PACK_SCHEMA_VERSION` in `shimmy_android_apk`.

## Lifecycle transitions

- Fresh, 0 to 1 or 0 to N: every supplied edition is extracted into its own pack.
- Code only update: the same `pack_schema_version` and no media chosen. The wizard skips Parsing and
  replaces the binary, icons and `version.txt`. No ROM is asked for and no pack is touched.
- Schema bump: an installed pack has an older `pack_schema_version`. A supplied edition is replaced
  by swapping a finished folder in, so the old files leave with it and no zombie file stays. An
  older edition that was not supplied stays tracked and the wizard warns to upgrade or remove it.
  Saves are kept.
- Repeat reinstall: the same media gives the same pack bytes and the same manifest bytes.
- 1 to 2: a new edition is added and the others stay.
- 2 to 1, compatible: the supplied edition is replaced and the other editions stay, unless the
  player marks one for removal or picks Clean Reinstall. Clean Reinstall replaces every pack and
  still keeps `user/`.
- Portable to Standard: `portable.txt` is removed and the wizard says where saves go now. Saves
  from portable play stay in `user/` and are not moved.

## Wizard state

`ShimmyWizardState` lists `editions[]` with `installed`, `compatible`, `supplied`,
`remove_requested` and an `action` of Add or Remove. It also holds `lifecycle`, `code_only`,
`notice` (a schema warning) and `save_notice` (where saves live after an install).
`shimmy_wizard_set_edition_removal` and `shimmy_wizard_set_clean_reinstall` set the choices.

## Boot

`shimmy_firstrun_ensure` reads the manifest. A pack at the build's `pack_schema_version` that the
game's `ready` callback accepts boots straight in with no wizard. A schema bump or a missing pack
extracts from media found beside the binary, or opens the in place wizard. Both keep `user/`. A root
with no manifest is judged by `ready` alone. Android checks the same file in `ShimmyGameData`.
