# Architecture

A port keeps its game code and one adapter. The kit holds everything the ports share.

## Parts

![Kit architecture](Artifacts/architecture.svg)

Source: [architecture.d2](diagrams/architecture.d2)

- The installer and uninstaller serve Windows and Linux. See [InstallersAndPortable](InstallersAndPortable).
- The crash reporter shows a native dialog on Windows and Linux, an Activity on Android and a card in the browser.
- The shared runtime covers video, audio, clock and the persistent folder on SDL3. It fills MoTech host contracts: the clock callback, the audio mixer and output backend, the GL host, the display modes and the file system. A game fits its viewport with `motech_viewport_fit`.
- A game opens a web link in the player's browser through `shimmy_runtime_open_url` in `shimmy/runtime/url.h`. It opens `http` and `https` links only and starts nothing in a headless or TestBench run. An Android NativeActivity game calls `shimmy_android_open_url`, which starts an ACTION_VIEW intent.
- Input, settings and the lookup of mod files belong to [MoTech](https://github.com/MoAttic/MoTech), which a game links beside the runtime.
- Android packaging builds the APK with the kit's own Activities.
- An Android game asks the player for a file through `shimmy/pick_file.h` and the `shimmy_pick_file` library. The kit copies the bytes to a path under the app's `filesDir` and does not read them.
- The web bundle carries the page and its host module. See [Browser](Browser).

## Port boundary

- A port reaches the kit through its adapter.
- The public headers are plain C23. A C++ port MUST include them inside `extern "C" { }`.
- The port finds, checks and prepares its own game data. The kit MUST NOT read or unpack it.
- A port repository MUST NOT hold Java, JavaScript or `HTML`. The kit owns those files.

## Build flow

![Build flow](Artifacts/build-flow.svg)

Source: [build-flow.d2](diagrams/build-flow.d2)

- A port fetches the kit at a pinned commit.
- One CMake project drives the native, Android and Emscripten builds.

The native build and its tests:

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

The build is ISO C23. A Linux, macOS or Android build takes the [MoTech lint profile](https://github.com/MoAttic/MoTech/blob/main/docs/C23SafetyAndTesting.md) from the pinned MoTech commit. That profile needs GCC or Clang 23, and Android needs NDK r29 or newer. Windows and browser builds do not take the profile yet.

The sanitizer build uses the `sanitize` preset, which reports a bad index instead of trapping it.

The WebAssembly build uses the `wasm` preset. See [Browser](Browser).
