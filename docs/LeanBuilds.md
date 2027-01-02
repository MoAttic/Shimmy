# Lean builds

How a port keeps its release files small.

## Compressed payloads

- `include/shimmy/payload.h` reads and writes one format, gzip with mtime 0, XFL 2 and OS 3.
- `shimmy_payload_compress` packs at the strongest effort, with the same bytes on every host.
- `shimmy_payload_decompress` is plain C with no zlib and no DLL. It refuses a truncated, corrupt,
  oversized or trailing stream before it returns a byte.
- `tools/shimmy_payload.c` is the build time packer: `shimmy_payload pack in out.gz`.

## Linux .run bundle

- `shimmy_pack_run` gzips the tar, so the stub unpacks with `tar -xzf -`.
- `--check` still runs `POSIX` `cksum` over the payload bytes, now the compressed bytes.
- `--extract <dir>` and the plain run behave as before.

## Windows installer that embeds the game

- `shimmy_embed_payload(TARGET t INPUT game.exe NAME game.exe FORMAT pe-x86-64)` from
  `cmake/ShimmyPayload.cmake` packs the file and links the stream in.
- The linker defines `_binary_game_exe_gz_start` and `_binary_game_exe_gz_end`.
- At install time call `shimmy_payload_decompress` on that range and write the result.
- A cross build compiles the packer with the host compiler, so no wine and no extra target is needed.

## Compile and link

- `shimmy_lean_global()` from `cmake/ShimmyLean.cmake` adds `-ffunction-sections -fdata-sections`
  and `--gc-sections` (`-dead_strip` on Apple). The library applies it to itself.
- `shimmy_strip_on_link(<target>...)` strips Release and MinSizeRel executables and shared libraries. Windows
  programs keep their symbols in a sidecar. See [WindowsRelease](WindowsRelease).
- `shimmy_configure_lean_sdl3()` runs before SDL3 is added. It turns off camera, sensor, tray,
  dialog, power, GPU API, test library, tests, install rules, OSS, `SNDIO`, `JACK`, OpenVR, Vivante and
  RPi. Video, audio, joystick, gamepad, haptic, `HIDAPI`, Wayland, X11, Pulse, `ALSA`, `WASAPI`,
  DirectSound, XInput, Vulkan and OpenGL stay. `KEEP SDL_GPU` leaves one option as the cache has it.
- The same call switches on PipeWire and the PulseAudio fallback, both loaded at run time, so a game
  has no hard dependency on either. SDL3 builds the PipeWire back end only where
  `libpipewire-0.3-dev` is installed for the target architecture (x86_64, i386 or arm64), so a game
  lists that package in its own build requirements.

## Build cache

- `cmake/ShimmyLinker.cmake` links the release programs of a Clang build through ThinLTO with `ld.lld`.
- The ThinLTO cache lies in `SHIMMY_THINLTO_CACHE_DIR` and stays under 2 GiB. `SHIMMY_THINLTO_JOBS` caps its threads.
- A port turns it on with `SHIMMY_THIN_LTO` and calls `shimmy_thin_lto(<target>...)` on its own targets.
- `SHIMMY_LINKER` with `shimmy_linker_global()` names the linker of every program, such as `lld` or `mold`.
- The MoTech libraries build with `-fno-lto` and without precompiled headers.
- Only the first configure of a MoTech pin needs the network.

## Android APK

- Every ELF native library is stripped with `llvm-strip --strip-unneeded` before it joins the APK.
  Without a strip tool the configure stops, unless `ALLOW_UNSTRIPPED` is given.
- The packer MUST refuse an APK whose libraries still carry a symbol table.
- Default mode: libraries stored, 16 KiB aligned, `extractNativeLibs="false"`. The system maps
  them from the APK. The APK is as large as the libraries and nothing is copied at install.
- `COMPRESS_NATIVE_LIBS`: libraries deflated at level 9, `extractNativeLibs="true"`. The APK
  shrinks by the compression ratio. Install copies each library into app storage, so the installed
  size is the libraries plus the APK, and first install is a little slower.
- The 16 KiB ELF segment alignment is a property of the linked library, not of the zip. Both
  modes run on 16 KiB page devices. Link with `-Wl,-z,max-page-size=16384`.
- Play Store builds that want the smallest download choose the compressed mode. A sideloaded game
  that values install size and start time keeps the stored mode.
