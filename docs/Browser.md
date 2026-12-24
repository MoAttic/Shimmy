# Browser

The kit builds a port to WebAssembly and wraps it in a generic page.

## Flow

![Browser flow](Artifacts/web-flow.svg)

Source: [web-flow.d2](diagrams/web-flow.d2)

- The game runs as a frame callback on `emscripten_set_main_loop_arg`.
- The runtime opens a WebGL2 context, detects WebGPU and keeps a letterbox viewport.
- Audio starts after the first click, key or touch.
- `WASMFS` on `OPFS` keeps settings and dropped files between visits.
- The drop zone streams each file with `File.slice` in 4 MiB chunks.

## Build

Activate a pinned Emscripten SDK first.

```sh
emcmake cmake -S . -B build-wasm -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build-wasm --parallel
ctest --test-dir build-wasm --output-on-failure
```

## Bundle

A port adds its bundle with `shimmy_add_web_bundle` from `cmake/ShimmyWebBundle.cmake`.

```cmake
shimmy_add_web_bundle(TARGET game TITLE "Game" INBOX_ACCEPT ".z64,.n64")
```

- `TARGET` MUST name an existing executable.
- `INBOX_ACCEPT` lists the file types of the drop zone. Without it the page has no drop zone.
- `PRELOAD_DIR` packs a folder into `/data`.
- The bundle lands in `web/<TARGET>/` of the build folder.
- It holds `index.html`, `index.js` and `index.wasm`.

## Serve

Threads and `OPFS` need cross-origin isolation. `emrun` of the Emscripten SDK sends the two headers that turn it on.

```sh
emrun --no-browser --port 8080 build-wasm/web/game/index.html
```

- The page opens at `http://localhost:8080/`.
- Another web server MUST send `Cross-Origin-Opener-Policy: same-origin`.
- It MUST also send `Cross-Origin-Embedder-Policy: require-corp`.

## Screenshots

The drop zone asks for the player's game files.

![Drop zone in the browser](screenshots/web/dropzone.png)

The runtime draws in a WebGL2 viewport.

![WebGL2 viewport in the browser](screenshots/web/runtime.png)

The crash card shows the error and the last log lines.

![Crash card in the browser](screenshots/web/crash.png)
