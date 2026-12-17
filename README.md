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

## Flows

Build

![Build flow](docs/diagrams/build-flow.svg)

Source: [docs/diagrams/build-flow.d2](docs/diagrams/build-flow.d2)

Browser

![Browser flow](docs/diagrams/web-flow.svg)

Source: [docs/diagrams/web-flow.d2](docs/diagrams/web-flow.d2)

## Screenshots

Installer
- WebAssembly: not applicable, the browser needs no install
- Linux, Windows, Android: captured by each port's own screenshot wave

Drop zone
- WebAssembly

![Drop zone in the browser](docs/screenshots/web/dropzone.png)

Runtime
- WebAssembly: WebGL2 canvas with the 4:3 letterbox viewport

![WebGL2 viewport in the browser](docs/screenshots/web/runtime.png)

Crash reporter
- WebAssembly: plain crash card with the last log lines
- Linux, Windows, Android: captured by each port's own screenshot wave

![Crash card in the browser](docs/screenshots/web/crash.png)

## Build

Desktop

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

WebAssembly with a pinned Emscripten SDK

```sh
emcmake cmake -S . -B build-wasm -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build-wasm
ctest --test-dir build-wasm --output-on-failure
python3 build-wasm/web/shimmy_smoke_web/serve.py 8080 build-wasm/web/shimmy_smoke_web
```

A port adds a bundle with `shimmy_add_web_bundle` from `cmake/ShimmyWebBundle.cmake`. It mounts storage with `shimmy_files_persist_mount` and runs its frames with `shimmy_clock_run`. Threads and OPFS need cross-origin isolation, so serve the bundle with `serve.py`.

## License

[MIT](LICENSE)
