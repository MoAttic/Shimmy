# Install manifest

Every desktop install MUST keep one `install-manifest.json` at its root. The module is
`include/shimmy/manifest.h` and `src/shimmy_manifest.c`.

## What it records

- The game, its version and the install mode.
- The program files: the executable, its icons, `version.txt` and `portable.txt`.

An update replaces the program files and nothing else.

## What it does not record

- Game data. The game finds, prepares and owns its own data.
- Player data. `user/` and the descriptor's preserved paths hold saves, settings and mods.

An install, update or reinstall MUST NOT create, change or delete a file in either.

## The file

```
{
  "manifest_format": 2,
  "game_id": "examplegame",
  "version": "1.2.0",
  "portable": false,
  "binary": [
    "examplegame",
    "version.txt"
  ]
}
```

- The file is written to a temporary name and renamed.
- The same input gives the same bytes.
- Unknown fields are skipped.

## Refusals

- A file of another `manifest_format` is refused. There is no conversion.
- A corrupt file is refused.
- The setup stops before it writes anything and asks the player to uninstall the earlier version.
- The uninstaller works without the manifest and can keep the saves.

## Install transitions

- A repeat install writes the same manifest bytes.
- Portable to Standard removes `portable.txt`, and the setup says where saves go now.
- Saves from portable play stay in `user/` and are not moved.
