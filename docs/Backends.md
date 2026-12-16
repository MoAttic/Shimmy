<!-- SPDX-License-Identifier: MIT -->
# Linux display backends

The Linux wizard and the shared crash report and uninstall dialog run one display independent
session on the `ShimmyLinuxBackend` vtable in
[`include/shimmy/linux_backend.h`](../include/shimmy/linux_backend.h). The current backend ABI is 2.

1. **Wayland** is built into `libshimmy` and is always tried first. It connects through
   `WAYLAND_DISPLAY` or the default `wayland-0` socket and draws the 2-pane RGBA frame into `wl_shm`
   buffers on an `xdg-shell` toplevel. Pointer and keyboard come from `wl_seat` with `xkbcommon`
   text input. Copy Report offers the text through `wl_data_device`.
2. **X11** is the optional plugin `shimmy_backend_x11.so` (`-DSHIMMY_LINUX_X11_PLUGIN=ON`, the
   default). The core loads it with `dlopen` from beside the binary only after Wayland fails. The
   core binary links no X11 library, so it runs on systems with zero X11 libraries installed. Copy
   Report owns the `CLIPBOARD` selection and answers `UTF8_STRING`, `text/plain` and `STRING`.

When neither backend starts, the program exits 1 and prints each cause with its fix.

## Portal

`libdbus-1` is loaded at run time, so it is not a link dependency.

- Browse buttons open the desktop file chooser through `xdg-desktop-portal` `FileChooser`. The
  built in picker opens when no portal answers.
- Open Folder and Report Issue use the portal `OpenURI` interface (`OpenDirectory` and `OpenURI`).
  `xdg-open` runs when no portal answers.

## Plugin ABI

A plugin exports `shimmy_linux_backend_entry(uint32_t abi)` and answers NULL for an ABI it does not
speak. A plugin built for ABI 1 is refused with its path named. ABI 2 added the optional
`set_clipboard` member.

## Dependencies

`pkg-config libwayland-dev wayland-protocols libxkbcommon-dev libdbus-1-dev`, plus `libx11-dev` for
the X11 plugin and `libfreetype-dev libfontconfig1-dev` for anti-aliased text.
`shimmy_add_run_bundle(... PLUGINS shimmy_backend_x11)` packs the plugin beside the installer in a
`.run` bundle.
