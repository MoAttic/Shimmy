<p align="center"><a href="https://ko-fi.com/moalawi"><img src="https://img.shields.io/badge/Support%20me%20on%20Ko--fi-f57873?style=for-the-badge&logo=ko-fi&logoColor=white" alt="Support me on Ko-fi"></a></p>

<!-- SPDX-License-Identifier: MIT -->
# Shimmy

Native installer, uninstaller, and crash reporter library for game ports on Windows, Linux, and Android.

<!-- Pending 3x3 matrix screenshot:
![Shimmy installer, crash report, and uninstaller on Windows, Linux, and Android](assets/shimmy-matrix.png)
-->

- **Install modes**: Standard (guided wizard, `version.txt`, per-user data, shortcuts) and Portable (`portable.txt` beside binary, `user/` data, no shortcuts). Never elevates.
- **Uninstaller**: `game --uninstall` GUI or `--silent` (`--keep-user-data` / `--remove-everything`).
- **Crash reporter**: async-signal-safe capture, shown on next start or via pre-spawned helper.

## Build

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

API headers live in [`include/shimmy`](include/shimmy). Full example in [`examples/minimal_game`](examples/minimal_game). Licensed under [MIT](LICENSE).
