/* SPDX-License-Identifier: MIT */
#include "shimmy/runtime/files.h"

#include <errno.h>
#include <string.h>
#include <stdlib.h>
#ifdef _WIN32
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

/** Mode of a new folder and size of the inbox path. */
enum { FOLDER_MODE = 0777, INBOX_PATH_BYTES = 512 };

/** Accepts only relative names whose parts no platform rewrites. */
static bool valid(const char *name) {
    if (!name || strpbrk(name, "\\:")) {
        return false;
    }
    while (true) {
        size_t n = strcspn(name, "/");
        if (!n || name[n - 1] == '.' || name[n - 1] == ' ') {
            return false;
        }
        if (!name[n]) {
            return true;
        }
        name += n + 1;
    }
}
#ifdef _WIN32
/** Opens a regular file under a root without following a reparse point.
 * Roots must remain stable during lookup. Reject junctions and symlinks. */
static FILE *read_layer(const char *root, const char *name) {
    char path[MAX_PATH];
    int n = snprintf(path, sizeof path, "%s/%s", root, name);
    if (n < 0 || (size_t)n >= sizeof path)
        return NULL;
    char *p = path + strlen(root) + 1;
    while ((p = strchr(p, '/')) != NULL) {
        *p = 0;
        DWORD flags = GetFileAttributesA(path);
        if (flags == INVALID_FILE_ATTRIBUTES || (flags & FILE_ATTRIBUTE_REPARSE_POINT))
            return NULL;
        *p++ = '/';
    }
    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                           FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return NULL;
    BY_HANDLE_FILE_INFORMATION info;
    if (GetFileType(h) != FILE_TYPE_DISK || !GetFileInformationByHandle(h, &info) ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
        CloseHandle(h);
        return NULL;
    }
    int fd = _open_osfhandle((intptr_t)h, _O_RDONLY | _O_BINARY);
    if (fd < 0) {
        CloseHandle(h);
        return NULL;
    }
    FILE *file = _fdopen(fd, "rb");
    if (!file)
        _close(fd);
    return file;
}
#else
/** Opens a regular file under a root without following a symlink. */
static FILE *read_layer(const char *root, const char *name) {
    int fd = open(root, O_DIRECTORY | O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return NULL;
    }
    char *copy = strdup(name);
    if (!copy) {
        close(fd);
        return NULL;
    }
    char *part = copy;
    while (fd >= 0) {
        char *slash = strchr(part, '/');
        if (slash) {
            *slash = 0;
        }
        int child = openat(
            fd, part, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK | (slash ? O_DIRECTORY : 0));
        close(fd);
        fd = child;
        if (!slash) {
            break;
        }
        part = slash + 1;
    }
    free(copy);
    if (fd < 0) {
        return NULL;
    }
    struct stat st;
    FILE *file = NULL;
    if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode)) {
        file = fdopen(fd, "rb");
    }
    if (!file) {
        close(fd);
    }
    return file;
}
#endif
/** Creates a folder, or accepts the one that is there. A file of that name is a failure. */
static bool make_folder(const char *path) {
#ifdef _WIN32
    if (CreateDirectoryA(path, NULL))
        return true;
    DWORD flags = GetFileAttributesA(path);
    return flags != INVALID_FILE_ATTRIBUTES && (flags & FILE_ATTRIBUTE_DIRECTORY);
#else
    if (mkdir(path, FOLDER_MODE) == 0) {
        return true;
    }
    struct stat st;
    return errno == EEXIST && stat(path, &st) == 0 && S_ISDIR(st.st_mode);
#endif
}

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
    bool mounted = make_folder(mount_path);
#endif
    if (!mounted || !make_folder(inbox)) {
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

FILE *shimmy_files_open(const ShimmyFiles *files, const char *name) {
    if (!files || !valid(name)) {
        return NULL;
    }
    if (files->count && !files->mods) {
        return NULL;
    }
    for (size_t i = 0; i < files->count; i++) {
        if (!files->mods[i] || !*files->mods[i]) {
            continue;
        }
        FILE *file = read_layer(files->mods[i], name);
        if (file) {
            return file;
        }
    }
    FILE *file = files->user && *files->user ? read_layer(files->user, name) : NULL;
    if (!file && files->base && *files->base) {
        file = read_layer(files->base, name);
    }
    return file;
}
