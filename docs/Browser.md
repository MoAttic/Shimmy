# Browser

The kit builds a port to WebAssembly and runs it in a page of its own or inside another page.

## Flow

![Browser flow](Artifacts/web-flow.svg)

Source: [web-flow.d2](diagrams/web-flow.d2)

- The page host is a C23 program in `web/`. Emscripten builds it into one ES module, `shimmy-host.mjs`.
- It checks the page, opens the graphics and starts the game. `web/js.c` is the only file that holds JavaScript.
- The game runs as a frame callback on `emscripten_set_main_loop_arg`.
- `WASMFS` on `OPFS` keeps settings and dropped files between visits.

## Build

Activate the Emscripten SDK first. It sets `EMSDK`, which the preset reads. The tests need Chromium.

```sh
cmake --preset wasm
cmake --build --preset wasm --parallel
ctest --preset wasm
emrun --browser chromium --kill-exit build-wasm/web/test_web_host/test_web_host.html
```

## Bundle

A port adds its bundle with `shimmy_add_web_bundle` from `cmake/ShimmyWebBundle.cmake`.

```cmake
shimmy_add_web_bundle(TARGET game TITLE "Game" INBOX_ACCEPT ".sav,.zip")
```

- `TARGET` MUST name an existing executable.
- `GRAPHICS` lists what the port can draw with, best first. The default is `webgpu webgl2`.
- `INBOX_ACCEPT` lists the file types of the drop zone. Without it the page has no drop zone.
- `PRELOAD_DIR` packs a folder into `/data`.
- The bundle lands in `web/<TARGET>/` of the build folder.
- It holds `index.html`, `shimmy-host.mjs`, `<TARGET>.mjs` and `<TARGET>.wasm`.

## Embed

Another page imports the same host and names a container that has a size.

```js
import mountShimmy from "./game/shimmy-host.mjs";
const host = await mountShimmy({
  container: document.querySelector("#game"),
  options: { module: "./game/game.mjs", title: "Game" },
});
await host.started;
```

- `graphics` and `requestDevice` choose the graphics API and open the WebGPU device.
- `inbox` takes `accept` and `chunkBytes` and turns the drop zone on.
- `keyboard` is `canvas`, so keys reach the game after a click on it. The bundled page uses `page`.
- `host.addFiles` puts files into the inbox and `host.exportSaves` downloads the saves.
- `host.started` rejects when the page cannot run the game. The container shows the reason.
- A game runs until its page goes away.

## Runtime

- **Graphics**: The host asks WebGPU for an adapter and takes WebGL2 when there is none. `shimmy_video_best_api` returns the result, and `emscripten_webgpu_get_device` returns the open device.
- **Size**: A `ResizeObserver` follows the container. The canvas has one pixel for each device pixel.
- **Audio**: The runtime resumes the audio context of SDL on the first click, key or touch that the browser counts.
- **Input**: `ShimmyInput` holds keys, mouse, gamepad and touches. The prompt family and `shimmy_input_meaning` come from the MoTech controller table. `shimmy_input_capture` turns on Pointer Lock.
- **Inbox**: The host streams each file with `File.slice` in 4 MiB chunks. A file gets its name once it is complete.
- **Saves**: `shimmy_files_export_saves` downloads the stored files as one zip without the inbox. The crash card has a button for it.

Every port on one origin shares one `OPFS` root. Two ports MUST NOT be served from the same origin.

## Serve

Threads and `OPFS` need cross-origin isolation. `emrun` of the Emscripten SDK sends the two headers that turn it on.

```sh
emrun --no-browser --port 8080 build-wasm/web/game/index.html
```

- The page opens at `http://localhost:8080/`.
- Another web server MUST send `Cross-Origin-Opener-Policy: same-origin`.
- It MUST also send `Cross-Origin-Embedder-Policy: require-corp` or `credentialless`.
- It MUST serve `.mjs` files as `text/javascript`.
- A frame around the page needs `allow="cross-origin-isolated; gamepad; fullscreen; autoplay"`.

The host names each missing header before it loads the game.

## Screenshots

The drop zone asks for the player's game files.

![Drop zone in the browser](screenshots/web/dropzone.png)

The runtime draws in a WebGL2 viewport.

![WebGL2 viewport in the browser](screenshots/web/runtime.png)

The crash card shows the error and the last log lines.

![Crash card in the browser](screenshots/web/crash.png)
