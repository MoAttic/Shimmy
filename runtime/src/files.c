/* SPDX-License-Identifier: MIT */
#include "shimmy/runtime/files.h"
#include "disk.h"

#include <stdio.h>

/** Mode of a new folder in the browser storage and size of the inbox path. */
enum { FOLDER_MODE = 0777, INBOX_PATH_BYTES = 512 };

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#include <emscripten/wasmfs.h>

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
#endif

bool shimmy_files_persist_mount(const char *mount_path) {
    if (!mount_path || !*mount_path) {
        return false;
    }
    char inbox[INBOX_PATH_BYTES];
    int n = snprintf(inbox, sizeof inbox, "%s/inbox", mount_path);
    if (n < 0 || (size_t)n >= sizeof inbox) {
        return false;
    }
#ifdef __EMSCRIPTEN__
    backend_t opfs = shimmy_js_opfs_ready() ? wasmfs_create_opfs_backend() : NULL;
    bool mounted = opfs && wasmfs_create_directory(mount_path, FOLDER_MODE, opfs) == 0;
#else
    bool mounted = shimmy_runtime_disk()->make_folder(mount_path);
#endif
    if (!mounted || !shimmy_runtime_disk()->make_folder(inbox)) {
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
