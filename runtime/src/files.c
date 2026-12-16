/* SPDX-License-Identifier: MIT */
#define _POSIX_C_SOURCE 200809L
#include "shimmy/runtime/files.h"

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
static bool valid(const char *name) {
    if (!name || strpbrk(name, "\\:"))
        return false;
    while (true) {
        size_t n = strcspn(name, "/");
        if (!n || name[n - 1] == '.' || name[n - 1] == ' ')
            return false;
        if (!name[n])
            return true;
        name += n + 1;
    }
}
#ifdef _WIN32
/* Roots must remain stable during lookup. Reject junctions and symlinks. */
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
static FILE *read_layer(const char *root, const char *name) {
    int fd = open(root, O_DIRECTORY | O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return NULL;
    char *copy = strdup(name);
    if (!copy) {
        close(fd);
        return NULL;
    }
    char *part = copy;
    while (fd >= 0) {
        char *slash = strchr(part, '/');
        if (slash)
            *slash = 0;
        int child = openat(
            fd, part, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK | (slash ? O_DIRECTORY : 0));
        close(fd);
        fd = child;
        if (!slash)
            break;
        part = slash + 1;
    }
    free(copy);
    if (fd < 0)
        return NULL;
    struct stat st;
    FILE *file = NULL;
    if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode))
        file = fdopen(fd, "rb");
    if (!file)
        close(fd);
    return file;
}
#endif
FILE *shimmy_files_open(const ShimmyFiles *files, const char *name) {
    if (!files || (files->count && !files->mods) || !valid(name))
        return NULL;
    for (size_t i = 0; i < files->count; i++) {
        if (!files->mods[i] || !*files->mods[i])
            continue;
        FILE *file = read_layer(files->mods[i], name);
        if (file)
            return file;
    }
    FILE *file = files->user && *files->user ? read_layer(files->user, name) : NULL;
    if (!file && files->base && *files->base)
        file = read_layer(files->base, name);
    return file;
}
