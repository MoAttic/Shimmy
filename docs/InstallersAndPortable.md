# Installers and Portable

The kit ships two release kinds for each platform. The Installer kind runs a wizard. The Portable kind runs from its own folder.

## Release file names

Every release file is named `Product-Version-Platform-Arch-Kind.Ext`. The kind is always spelled out as Installer or Portable.

- `Product-1.2.3-Windows-x86_64-Installer.exe`
- `Product-1.2.3-Windows-x86_64-Installer.msi`
- `Product-1.2.3-Windows-x86_64-Portable.zip`
- `Product-1.2.3-Linux-x86_64-Installer.run`
- `Product-1.2.3-Linux-x86_64-Portable.tar.gz`
- `Product-1.2.3-Linux-x86_64-Portable.AppImage`
- `Product-1.2.3-Android-Universal-Installer.apk`
- `SHA256SUMS`

A desktop name without Installer or Portable MUST be refused. The code is `include/shimmy/release.h`.

## Installer

- One wizard serves Windows and Linux.
- The wizard writes `install-manifest.json`. See [InstallManifest](InstallManifest).
- The Linux `.run` bundle comes from `shimmy_add_run_bundle` in `cmake/ShimmyRunBundle.cmake`.
- The uninstaller is `include/shimmy/uninstall.h`.
- The uninstaller MUST NOT delete `user/`.
- Windows packages, signing and the release gate are on [WindowsRelease](WindowsRelease).

## Portable

- The archive comes from `shimmy_add_portable_archive` in `cmake/ShimmyPortableArchive.cmake`.
- The archive holds four top level files: the game binary, `portable.txt`, `README.txt` and `LICENSE`.
- `portable.txt` beside the binary selects Portable mode.
- Saves, settings and crash reports stay in `user/` beside the game.
- Deleting `portable.txt` selects the Standard per-user folders.

## Standard and Portable roots

- `shimmy_paths_resolve` answers the active roots. The header is `include/shimmy/paths.h`.
- Portable to Standard removes `portable.txt`. Saves stay in `user/` and are not moved.
- The wizard MUST say where saves go after the switch.

## Android

- The Android installer packs a universal APK with no Java in the port.
- The APK is built by `cmake/ShimmyAndroidApk.cmake`.
- See [LeanBuilds](LeanBuilds) for strip and compression modes.

## Browser

- The browser release is a web bundle. See [Browser](Browser) for its build and its server.
