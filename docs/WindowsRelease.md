# Windows release

How a port ships Windows programs that scanners and players can trust.

## Strip with a symbol sidecar

- `shimmy_strip_on_link(<target>...)` from `cmake/ShimmyLean.cmake` handles Release and MinSizeRel.
- The symbol table and debug sections go to `<program>.debug` beside the program.
- Keep that file with the release records. Symbolicate a crash report against it with `llvm-addr2line` or
  `llvm-symbolizer`. GNU `addr2line` cannot read it.
- Build with `-g` as well when a crash report needs source lines.

## The release gate

- `shimmy_pe_check release <program.exe> unsigned|signed` runs offline and prints what it measured.
- It refuses a COFF symbol table, a `.debug` section, a long section name and bytes after the last section.
- It refuses a program without one manifest numbered 1 and an icon group numbered 1.
- It wants a signature exactly when a signing provider signed the program.
- Packaging and the Windows Portable archive run it, so a dirty program fails the build.

## Packages

- `shimmy_add_windows_package` from `cmake/ShimmyWindowsPackage.cmake` gates, signs and packages.
- Build it by name with `cmake --build <dir> --target <name>`.
- The `setup` driver releases the port's single file setup program under its release name.
- The `msi` driver makes a Windows Installer package with `wixl` from the `wixl` package.
- `msi` needs `MANUFACTURER` and an `UPGRADE_CODE` GUID that never changes for one product.
- `shimmy_register_windows_package_driver` adds another driver.

## Signing

- The provider `unsigned` is built in and is what ships today.
- `shimmy_register_windows_signing_provider` adds an Authenticode provider with a script that signs in place.
- Every package names its provider. There is no default.

## Debug and Release parity

- `cmake/ShimmyCheckParity.cmake` runs a Debug and a stripped Release program and compares exit status and output.
- `EMULATOR` runs programs of another system.
- `cmake --build <build> --target shimmy_core_parity` compares the whole core suite on Linux. `ci/build` and the
  Linux job of GitHub run it.

## Scan on public tags

- `cmake/ShimmyVirusScan.cmake` uploads tagged public programs to VirusTotal when `VT_API_KEY` is set.
- It appends scores and links to the release notes. It warns and never blocks.
- Anything uploaded becomes public, so a private repository uploads nothing.

```sh
cmake -DFILES=<program.exe> -DREF="$GITHUB_REF" -DVISIBILITY=public -DWORK=scan -DSUMMARY=notes.md \
  -P cmake/ShimmyVirusScan.cmake
```
