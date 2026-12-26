/* SPDX-License-Identifier: MIT */
/* The file system of the operating system behind the helpers of shimmy_fs.h. */
#include "shimmy_fs.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <direct.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#if defined(_WIN32)

static bool widen(const char *src, wchar_t *dst, int cap)
{
    return MultiByteToWideChar(CP_UTF8, 0, src, -1, dst, cap) > 0;
}

static bool narrow(const wchar_t *src, char *dst, int cap)
{
    return WideCharToMultiByte(CP_UTF8, 0, src, -1, dst, cap, NULL, NULL) > 0;
}

static ShimmyFsKind system_kind(const char *path)
{
    wchar_t w[MAX_PATH * 4];
    if (!widen(path, w, MAX_PATH * 4))
        return SHIMMY_FS_ABSENT;
    DWORD a = GetFileAttributesW(w);
    if (a == INVALID_FILE_ATTRIBUTES)
        return SHIMMY_FS_ABSENT;
    if (a & FILE_ATTRIBUTE_REPARSE_POINT)
        return SHIMMY_FS_LINK;
    return (a & FILE_ATTRIBUTE_DIRECTORY) ? SHIMMY_FS_DIR : SHIMMY_FS_FILE;
}

static bool system_is_dir(const char *path)
{
    wchar_t w[MAX_PATH * 4];
    if (!widen(path, w, MAX_PATH * 4))
        return false;
    DWORD a = GetFileAttributesW(w);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

static int system_make_dir(const char *path)
{
    wchar_t w[MAX_PATH * 4];
    if (!widen(path, w, MAX_PATH * 4))
        return EILSEQ;
    if (_wmkdir(w) == 0)
        return 0;
    int cause = errno;
    if (system_is_dir(path))
        return 0;
    return cause == EEXIST ? ENOTDIR : cause;
}

static bool system_remove_file(const char *path)
{
    wchar_t w[MAX_PATH * 4];
    if (!widen(path, w, MAX_PATH * 4))
        return false;
    DWORD a = GetFileAttributesW(w);
    if (a == INVALID_FILE_ATTRIBUTES)
        return true;
    if (a & FILE_ATTRIBUTE_READONLY)
        SetFileAttributesW(w, a & ~(DWORD)FILE_ATTRIBUTE_READONLY);
    /* A junction or folder link is a folder to Windows. This removes the link, never its target. */
    if ((a & FILE_ATTRIBUTE_DIRECTORY) && (a & FILE_ATTRIBUTE_REPARSE_POINT))
        return RemoveDirectoryW(w) || GetFileAttributesW(w) == INVALID_FILE_ATTRIBUTES;
    return DeleteFileW(w) || GetFileAttributesW(w) == INVALID_FILE_ATTRIBUTES;
}

static bool system_remove_dir(const char *path)
{
    wchar_t w[MAX_PATH * 4];
    if (!widen(path, w, MAX_PATH * 4))
        return false;
    return RemoveDirectoryW(w) || GetFileAttributesW(w) == INVALID_FILE_ATTRIBUTES;
}

static bool system_move(const char *src, const char *dst)
{
    wchar_t ws[MAX_PATH * 4];
    wchar_t wd[MAX_PATH * 4];
    return widen(src, ws, MAX_PATH * 4) && widen(dst, wd, MAX_PATH * 4) &&
           MoveFileExW(ws, wd, MOVEFILE_REPLACE_EXISTING);
}

static bool system_list(const char *dir, ShimmyFsEntryFn fn, void *userdata)
{
    char pattern[MAX_PATH * 4];
    wchar_t wpat[MAX_PATH * 4];
    if (!shimmy_fs_join(pattern, sizeof pattern, dir, "*") || !widen(pattern, wpat, MAX_PATH * 4))
        return false;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(wpat, &fd);
    if (h == INVALID_HANDLE_VALUE) {
        DWORD cause = GetLastError();
        return cause == ERROR_FILE_NOT_FOUND || cause == ERROR_PATH_NOT_FOUND;
    }
    bool ok = true;
    bool stopped = false;
    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0)
            continue;
        char name[MAX_PATH * 4];
        if (!narrow(fd.cFileName, name, (int)sizeof name)) {
            ok = false;
            stopped = true;
            break;
        }
        /* A reparse point is listed as a file so a tree walk removes the link, never its target. */
        bool is_dir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
                      !(fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT);
        if (!fn(name, is_dir, userdata)) {
            stopped = true;
            break;
        }
    } while (FindNextFileW(h, &fd));
    if (!stopped && GetLastError() != ERROR_NO_MORE_FILES)
        ok = false;
    FindClose(h);
    return ok;
}

static FILE *open_read(const char *path)
{
    wchar_t w[MAX_PATH * 4];
    return widen(path, w, MAX_PATH * 4) ? _wfopen(w, L"rb") : NULL;
}

static FILE *open_write(const char *path)
{
    wchar_t w[MAX_PATH * 4];
    return widen(path, w, MAX_PATH * 4) ? _wfopen(w, L"wb") : NULL;
}

/* Windows names an executable by its extension. */
static bool mark_executable(FILE *f)
{
    (void)f;
    return true;
}

#else

static ShimmyFsKind system_kind(const char *path)
{
    struct stat st;
    if (lstat(path, &st) != 0) {
        return SHIMMY_FS_ABSENT;
    }
    if (S_ISLNK(st.st_mode)) {
        return SHIMMY_FS_LINK;
    }
    return S_ISDIR(st.st_mode) ? SHIMMY_FS_DIR : SHIMMY_FS_FILE;
}

static bool system_is_dir(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static int system_make_dir(const char *path)
{
    if (mkdir(path, 0755) == 0) {
        return 0;
    }
    int cause = errno;
    if (system_is_dir(path)) {
        return 0;
    }
    return cause == EEXIST ? ENOTDIR : cause;
}

static bool system_remove_file(const char *path)
{
    return unlink(path) == 0 || errno == ENOENT;
}

static bool system_remove_dir(const char *path)
{
    return rmdir(path) == 0 || errno == ENOENT;
}

static bool system_move(const char *src, const char *dst)
{
    return rename(src, dst) == 0;
}

static bool system_list(const char *dir, ShimmyFsEntryFn fn, void *userdata)
{
    DIR *d = opendir(dir);
    if (!d) {
        return errno == ENOENT;
    }
    bool ok = true;
    for (;;) {
        errno = 0;
        const struct dirent *ent = readdir(d);
        if (!ent) {
            ok = errno == 0;
            break;
        }
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) {
            continue;
        }
        char full[4096];
        struct stat st;
        if (!shimmy_fs_join(full, sizeof full, dir, ent->d_name)) {
            ok = false;
            break;
        }
        if (lstat(full, &st) != 0) {
            if (errno == ENOENT) {
                continue; /* Removed since the folder was read. */
            }
            ok = false;
            break;
        }
        if (!fn(ent->d_name, S_ISDIR(st.st_mode), userdata)) {
            break;
        }
    }
    closedir(d);
    return ok;
}

static FILE *open_read(const char *path)
{
    return fopen(path, "rb");
}

static FILE *open_write(const char *path)
{
    return fopen(path, "wb");
}

static bool mark_executable(FILE *f)
{
    return fchmod(fileno(f), 0755) == 0;
}

#endif

static long system_size(const char *path)
{
    FILE *f = open_read(path);
    if (!f) {
        return -1;
    }
    long size = fseek(f, 0, SEEK_END) == 0 ? ftell(f) : -1;
    return fclose(f) == 0 ? size : -1;
}

static long system_read(const char *path, bool tail, void *out, size_t cap)
{
    FILE *f = open_read(path);
    if (!f) {
        return -1;
    }
    bool ok = true;
    if (tail) {
        long size = fseek(f, 0, SEEK_END) == 0 ? ftell(f) : -1;
        long skip = size > (long)cap ? size - (long)cap : 0;
        ok = size >= 0 && fseek(f, skip, SEEK_SET) == 0;
    }
    size_t n = ok ? fread(out, 1, cap, f) : 0;
    ok = ok && !ferror(f);
    ok = fclose(f) == 0 && ok;
    return ok ? (long)n : -1;
}

static bool system_write(const char *path, const void *data, size_t len, bool executable)
{
    FILE *f = open_write(path);
    if (!f) {
        return false;
    }
    bool ok = fwrite(data, 1, len, f) == len;
    if (executable && !mark_executable(f)) {
        ok = false;
    }
    if (fclose(f) != 0) {
        ok = false;
    }
    return ok;
}

const ShimmyFsOps shimmy_fs_system = {
    .kind = system_kind,
    .is_dir = system_is_dir,
    .make_dir = system_make_dir,
    .remove_file = system_remove_file,
    .remove_dir = system_remove_dir,
    .move = system_move,
    .list = system_list,
    .size = system_size,
    .read = system_read,
    .write = system_write,
};
