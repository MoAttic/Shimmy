# Release Standard

Every game port ships two kinds of desktop release, an Installer and a Portable archive. `shimmy_release standard DIR` checks the project in DIR against the rules below. The code is `src/shimmy_standard.c` and its two sibling files.

## The dual release

A release holds these files, each named `Product-Version-Platform-Arch-Kind.Ext` by `include/shimmy/release.h`, and the kind is always spelled out.

- Installer, Windows: an exe such as `Game-1.2.3-Windows-x86_64-Installer.exe`.
- Installer, Linux: a run such as `Game-1.2.3-Linux-x86_64-Installer.run`.
- Installer, Android: an apk such as `Game-1.2.3-Android-Universal-Installer.apk`.
- Portable, Windows: a zip such as `Game-1.2.3-Windows-x86_64-Portable.zip`.
- Portable, Linux: a tar.gz such as `Game-1.2.3-Linux-x86_64-Portable.tar.gz`.
- `SHA256SUMS`, one line per file above.

A game that already spells its names in lower case keeps that spelling for both kinds. The kind stays in the name, so a portable launcher glob never matches an installer.

The [Portable archive](InstallersAndPortable) holds the game binary, `portable.txt`, `README.txt` and `LICENSE`, and no game data.

## The release job

- **release.installer:** the workflow builds and publishes the exe, the run and the apk.
- **release.portable:** it also publishes the zip and the tar.gz.
- **release.checksums:** `SHA256SUMS` lists every file with its hash.
- **release.scan:** a YARA-X scan runs over every file, and the receipt MUST show zero matches and zero errors.
- **release.attest:** build provenance attestations cover every file, and the receipt names the attestation id.
- **release.marker:** the packaging writes `portable.txt` beside the binary, through `ShimmyPortableArchive` or by hand.

The release notes show one row per file, so both kinds sit in the same scan table.

## Text

- **release.markdown:** a Markdown file keeps under 150 lines and 8 KiB. The README keeps under 80 lines and 4 KiB and holds no pipe table. No file holds a middle dot.
- **release.hotkey:** no source binds the F1 key or the L1 plus R1 pair as a host hotkey.
- **release.ui-leak:** no string a player reads names an internal toolkit.

## Packs

These rules apply to a tree with a `packs/` folder, an install manifest or a pack schema.

- **release.install-manifest:** an `install-manifest` file sets `pack_schema_version`, and a source reads it.
- **release.pack-edition:** each pack under `packs/` has a manifest with an `edition` key.
- **release.user-bucket:** the manifest names the `user_bucket`, and nothing removes it.
- **release.legacy-fallback:** no source or packaging text about packs holds a legacy, fallback or compat path.

The command prints one line per finding. It exits 0 when clean, 1 with findings and 2 when the tree cannot be read.
