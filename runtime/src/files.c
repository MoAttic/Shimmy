/* SPDX-License-Identifier: MIT */
#include "shimmy/runtime/files.h"

#include <stdio.h>

#include <motech/status.h>

/** Size of the inbox path. */
enum { INBOX_PATH_BYTES = 512 };

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#include <emscripten/wasmfs.h>

/** Mode of a new folder in the browser storage. */
enum { FOLDER_MODE = 0777 };

/** The OPFS backend blocks on a worker that only a page with OPFS and cross-origin isolation has. */
EM_JS(int, shimmy_js_opfs_ready, (void), {
    var host = globalThis;
    var storage = host.navigator && host.navigator.storage;
    if (!storage || !storage.getDirectory || !host.SharedArrayBuffer)
        return 0;
    if (host.crossOriginIsolated === void 0)
        return 1;
    return host.crossOriginIsolated ? 1 : 0;
})
#endif

static ShimmyFileReady upload_ready;
static void *upload_arg;

#ifdef __EMSCRIPTEN__
/** The page host then knows where to put dropped files. Only a page has these hooks. */
EM_JS(void, shimmy_js_persist_mounted, (const char *path), {
    if (Module["shimmyPersistMounted"])
        Module["shimmyPersistMounted"](UTF8ToString(path));
})
static_assert(true, "ends the piece above as a declaration does");
#endif

/** Makes the folder of a mount, on the OPFS backend in a browser. */
static bool make_mount(const MoTechFs *fs, const char *mount_path) {
#ifdef __EMSCRIPTEN__
    (void)fs;
    backend_t opfs = shimmy_js_opfs_ready() ? wasmfs_create_opfs_backend() : NULL;
    return opfs && wasmfs_create_directory(mount_path, FOLDER_MODE, opfs) == 0;
#else
    return fs->mkdir(fs->self, mount_path) == MOTECH_OK;
#endif
}

bool shimmy_files_persist_mount(const MoTechFs *fs, const char *mount_path) {
    const bool no_fs = !fs || !fs->mkdir;
    const bool no_path = !mount_path || !*mount_path;
    if (no_fs || no_path) {
        return false;
    }
    char inbox[INBOX_PATH_BYTES];
    int n = snprintf(inbox, sizeof inbox, "%s/inbox", mount_path);
    if (n < 0 || (size_t)n >= sizeof inbox) {
        return false;
    }
    if (!make_mount(fs, mount_path) || fs->mkdir(fs->self, inbox) != MOTECH_OK) {
        return false;
    }
#ifdef __EMSCRIPTEN__
    shimmy_js_persist_mounted(mount_path);
#endif
    return true;
}

#ifdef __EMSCRIPTEN__
/** Asks the page to download the saves when it can. */
EM_JS(int, shimmy_js_export_saves, (void), {
    if (!Module["shimmyExportSaves"])
        return 0;
    Module["shimmyExportSaves"]();
    return 1;
})
#endif

bool shimmy_files_export_saves(void) {
#ifdef __EMSCRIPTEN__
    return shimmy_js_export_saves() != 0;
#else
    return false;
#endif
}

void shimmy_files_on_upload(ShimmyFileReady ready, void *arg) {
    upload_ready = ready;
    upload_arg = arg;
}

#ifdef __EMSCRIPTEN__
EMSCRIPTEN_KEEPALIVE
#endif
void shimmy_files_upload_done(const char *path, uint64_t size) {
    if (upload_ready) {
        upload_ready(upload_arg, path, size);
    }
}
