# Installer and Runtime Kit

The kit is the shared installer, uninstaller, crash reporter and runtime for our game ports on Windows, Linux, Android and the browser.

## Guide

- [Architecture](Architecture) shows the parts of the kit, the port boundary and the build flow.
- [Browser](Browser) covers the WebAssembly build, the web bundle and its server.
- [InstallManifest](InstallManifest) defines `install-manifest.json` and what an install may change.
- [InstallersAndPortable](InstallersAndPortable) covers installer and portable release files.
- [LeanBuilds](LeanBuilds) explains how a port keeps its release files small.
- [Meta](Meta) defines how to write and maintain these pages.
- [ReleaseStandard](ReleaseStandard) lists what a game release holds and how it is checked.
- [WindowsRelease](WindowsRelease) covers stripping, the release gate, packages, signing and scans.
- [Toolchains](Toolchains) covers the Windows, Android and ARM cross builds and the build helpers.
