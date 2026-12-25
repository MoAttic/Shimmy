<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/assets/shimmy-banner-dark.png">
    <source media="(prefers-color-scheme: light)" srcset="docs/assets/shimmy-banner-light.png">
    <img alt="Shimmy" src="docs/assets/shimmy-banner-light.png" width="380">
  </picture>
</p>

<!-- SPDX-License-Identifier: MIT -->
The shared installer, uninstaller, crash reporter and runtime for our game ports on Windows, Linux, Android and the browser.

## Features

- One setup wizard for Windows and Linux, [installed or portable](docs/InstallersAndPortable.md).
- Android game Activities and APK packaging.
- Crash reports on Windows, Linux, Android and in the browser.
- Video, audio, input, clock, files and settings on SDL3.
- WebAssembly bundle with a drop zone and [saved files](docs/Browser.md).

## Tenets

- **Saves are never touched**: No install, update or reinstall changes the player's saves, settings or mods ([Install Manifest](docs/InstallManifest.md)).
- **Game data stays with the game**: The kit installs and runs a port. The port finds and prepares its own data ([Architecture](docs/Architecture.md)).
- **No guessing**: A setup refuses a folder whose install record it cannot read ([Install Manifest](docs/InstallManifest.md)).
- **Installed or portable**: Each desktop release comes both ways, and its file name says which one it is ([Installers and Portable](docs/InstallersAndPortable.md)).
- **Ports stay plain**: The kit holds the Java, JavaScript and HTML so a port does not have to ([Architecture](docs/Architecture.md)).
- **Small downloads**: Game files are compressed, unused code is dropped and native libraries are stripped ([Lean Builds](docs/LeanBuilds.md)).

## Build

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

The WebAssembly build has its own steps in [Browser](docs/Browser.md).

## Documentation

[Wiki](docs/Home.md) | [Architecture](docs/Architecture.md) | [Browser](docs/Browser.md) | [Install Manifest](docs/InstallManifest.md) | [MIT License](LICENSE)
