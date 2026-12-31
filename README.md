<p align="center"><a href="https://github.com/MoAttic/CakeUnbake">unbake</a> | <a href="https://github.com/MoAttic/MoTech">motech</a> | <a href="https://github.com/MoAttic/Shimmy"><b>shimmy</b></a> | <a href="https://github.com/MoAttic/MoA">moa</a></p>

<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/assets/shimmy-banner-dark.png">
    <source media="(prefers-color-scheme: light)" srcset="docs/assets/shimmy-banner-light.png">
    <img alt="Shimmy" src="docs/assets/shimmy-banner-light.png" width="380">
  </picture>
</p>

<!-- SPDX-License-Identifier: MIT -->
The shared installer, crash reporter and runtime for our game ports.

## Features

- **Platforms**: **Linux**, **Windows**, **Android**, and **Web**.
- One setup wizard, [installed or portable](docs/InstallersAndPortable.md).
- Crash reports on every platform.
- Video, audio, clock and a persistent folder on SDL3.
- Web links that open in the player's own browser.
- Android game Activities and APK packaging.
- [Web page host](docs/Browser.md) with WebGPU, WebGL2, a drop zone and saved files.

## Tenets

- **Saves are never touched**: No install, update or reinstall changes the player's saves, settings or mods ([Install Manifest](docs/InstallManifest.md)).
- **Game data stays with the game**: The kit installs and runs a port. The port finds and prepares its own data ([Architecture](docs/Architecture.md)).
- **No guessing**: A setup refuses a folder whose install record it cannot read ([Install Manifest](docs/InstallManifest.md)).
- **Installed or portable**: Each desktop release comes both ways, and its file name says which one it is ([Installers and Portable](docs/InstallersAndPortable.md)).
- **Ports stay plain**: The kit holds the Java, JavaScript and HTML so a port does not have to ([Architecture](docs/Architecture.md)).
- **Small downloads**: Game files are compressed, unused code is dropped and native libraries are stripped ([Lean Builds](docs/LeanBuilds.md)).

## Documentation

[Wiki](docs/Home.md) | [Architecture](docs/Architecture.md) | [Browser](docs/Browser.md) | [Install Manifest](docs/InstallManifest.md) | [MIT License](LICENSE)
