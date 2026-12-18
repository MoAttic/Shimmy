<p align="center"><a href="https://ko-fi.com/moalawi"><img src="https://img.shields.io/badge/Support%20me%20on%20Ko--fi-f57873?style=for-the-badge&logo=ko-fi&logoColor=white" alt="Support me on Ko-fi"></a></p>

<!-- SPDX-License-Identifier: MIT -->
# Installer and Runtime Kit

Shared installer, uninstaller, crash reporter and runtime for our game ports on Windows, Linux, Android and the browser.

## Architecture

![Kit architecture](docs/diagrams/architecture.svg)

Source: [docs/diagrams/architecture.d2](docs/diagrams/architecture.d2)

## Features

Installer and uninstaller
- One wizard on Windows and Linux, portable or installed
- Multi-media selection and Ko-fi support badge on the finish screen
- Desktop shortcuts with real icons
- Android installer, game Activities and APK packaging with no Java in the port

Crash reporter
- Native crash dialog on Windows and Linux
- Android crash report Activity
- Plain crash card in the browser

Shared runtime
- Video, audio, input, clock, files and config on SDL3
- Layered files: mods, then user, then base
- Atomic settings save by path

WebAssembly
- Frame callback on `emscripten_set_main_loop_arg`
- Letterbox viewport helper, WebGL2 context, WebGPU detection
- Audio unlocked by the first click, key or touch
- WASMFS on OPFS keeps settings and dropped files between visits
- Drop zone streams files with `File.slice` in 4 MiB chunks
- Generic web shell, so a port repository holds no JavaScript or HTML

Repository gate
- `tools/shimmy_gate.c` is one C file with no dependency that builds in under a second
- Checks language, markdown bounds, format, hygiene and commit messages
- Every port runs the same tool in its CI
- A change to the tool opens a pin bump pull request in each consumer, see `.github/workflows/pin-bump.yml`

## Flows

![Build flow](docs/diagrams/build-flow.svg)

![Browser flow](docs/diagrams/web-flow.svg)

## Screenshots

Drop zone, runtime viewport and crash card in the browser. The installer and the
native crash reporter are captured by each port's own screenshot wave.

![Drop zone in the browser](docs/screenshots/web/dropzone.png)

![WebGL2 viewport in the browser](docs/screenshots/web/runtime.png)

![Crash card in the browser](docs/screenshots/web/crash.png)

## Build

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

WebAssembly with a pinned Emscripten SDK: configure with `emcmake cmake -G Ninja`,
build, run `ctest`, then serve the bundle with `serve.py`.

A port adds a bundle with `shimmy_add_web_bundle` from `cmake/ShimmyWebBundle.cmake`.
Threads and OPFS need cross-origin isolation, so serve the bundle with `serve.py`.

## License

[MIT](LICENSE)
