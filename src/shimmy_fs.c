/* SPDX-License-Identifier: MIT */
#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "shimmy_fs.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

static void set_err(char *err, size_t cap, const char *what, const char *path)
{
    if (err && cap)
        snprintf(err, cap, "%s: %s", what, path ? path : "(none)");
}

static bool is_sep(char c)
{
#if defined(_WIN32)
    return c == '\\' || c == '/';
#else
    return c == '/';
#endif
}

void shimmy_fs_strip_seps(char *path)
{
    if (!path)
        return;
    size_t len = strlen(path);
    while (len > 1 && is_sep(path[len - 1])) {
#if defined(_WIN32)
        if (len == 3 && path[1] == ':')
            break;
#endif
        path[--len] = '\0';
    }
}

bool shimmy_fs_join(char *out, size_t cap, const char *base, const char *leaf)
{
    if (!out || cap == 0 || !base || !base[0] || !leaf)
        return false;
    while (is_sep(*leaf))
        ++leaf;
    size_t blen = strlen(base);
    while (blen > 1 && is_sep(base[blen - 1]))
        --blen;
    bool need_sep = !(blen > 0 && is_sep(base[blen - 1])) && leaf[0];
    int n = snprintf(out, cap, "%.*s%s%s", (int)blen, base, need_sep ? SHIMMY_SEP_STR : "", leaf);
    return n > 0 && (size_t)n < cap;
}

bool shimmy_fs_copy_path(char *out, size_t cap, const char *path)
{
    if (!out || cap == 0)
        return false;
    size_t len = path ? strlen(path) : cap;
    if (len >= cap) {
        out[0] = '\0';
        return false;
    }
    memmove(out, path, len + 1);
    return true;
}

bool shimmy_fs_path_within(const char *child, const char *parent)
{
    if (!child || !parent || !child[0] || !parent[0])
        return false;
    size_t plen = strlen(parent);
    while (plen > 1 && is_sep(parent[plen - 1]))
        --plen;
#if defined(_WIN32)
    if (_strnicmp(child, parent, plen) != 0)
        return false;
#else
    if (strncmp(child, parent, plen) != 0)
        return false;
#endif
    char next = child[plen];
    return next == '\0' || is_sep(next) || (plen > 0 && is_sep(parent[plen - 1]));
}

#if defined(_WIN32)

static bool widen(const char *src, wchar_t *dst, int cap)
{
    return src && MultiByteToWideChar(CP_UTF8, 0, src, -1, dst, cap) > 0;
}

static bool narrow(const wchar_t *src, char *dst, int cap)
{
    return WideCharToMultiByte(CP_UTF8, 0, src, -1, dst, cap, NULL, NULL) > 0;
}

bool shimmy_fs_exists(const char *path)
{
    wchar_t w[MAX_PATH * 4];
    return widen(path, w, MAX_PATH * 4) && GetFileAttributesW(w) != INVALID_FILE_ATTRIBUTES;
}

bool shimmy_fs_is_dir(const char *path)
{
    wchar_t w[MAX_PATH * 4];
    if (!widen(path, w, MAX_PATH * 4))
        return false;
    DWORD a = GetFileAttributesW(w);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

bool shimmy_fs_remove_file(const char *path)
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

static bool is_link(const char *path)
{
    wchar_t w[MAX_PATH * 4];
    if (!widen(path, w, MAX_PATH * 4))
        return false;
    DWORD a = GetFileAttributesW(w);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_REPARSE_POINT);
}

bool shimmy_fs_remove_empty_dir(const char *path)
{
    wchar_t w[MAX_PATH * 4];
    if (!widen(path, w, MAX_PATH * 4))
        return false;
    return RemoveDirectoryW(w) || GetFileAttributesW(w) == INVALID_FILE_ATTRIBUTES;
}

bool shimmy_fs_list(const char *dir, ShimmyFsEntryFn fn, void *userdata)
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

bool shimmy_fs_rename(const char *src, const char *dst)
{
    wchar_t ws[MAX_PATH * 4];
    wchar_t wd[MAX_PATH * 4];
    return widen(src, ws, MAX_PATH * 4) && widen(dst, wd, MAX_PATH * 4) &&
           MoveFileExW(ws, wd, MOVEFILE_REPLACE_EXISTING);
}

static FILE *open_file(const char *path, const wchar_t *mode)
{
    wchar_t w[MAX_PATH * 4];
    if (!widen(path, w, MAX_PATH * 4))
        return NULL;
    return _wfopen(w, mode);
}

#else

bool shimmy_fs_exists(const char *path)
{
    struct stat st;
    return path && lstat(path, &st) == 0;
}

bool shimmy_fs_is_dir(const char *path)
{
    struct stat st;
    return path && stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static bool is_link(const char *path)
{
    struct stat st;
    return lstat(path, &st) == 0 && S_ISLNK(st.st_mode);
}

bool shimmy_fs_remove_file(const char *path)
{
    return unlink(path) == 0 || errno == ENOENT;
}

bool shimmy_fs_remove_empty_dir(const char *path)
{
    return rmdir(path) == 0 || errno == ENOENT;
}

bool shimmy_fs_list(const char *dir, ShimmyFsEntryFn fn, void *userdata)
{
    DIR *d = opendir(dir);
    if (!d)
        return errno == ENOENT;
    bool ok = true;
    for (;;) {
        errno = 0;
        struct dirent *ent = readdir(d);
        if (!ent) {
            ok = errno == 0;
            break;
        }
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0)
            continue;
        char full[4096];
        struct stat st;
        if (!shimmy_fs_join(full, sizeof full, dir, ent->d_name)) {
            ok = false;
            break;
        }
        if (lstat(full, &st) != 0) {
            if (errno == ENOENT)
                continue; /* Removed since the folder was read. */
            ok = false;
            break;
        }
        if (!fn(ent->d_name, S_ISDIR(st.st_mode), userdata))
            break;
    }
    closedir(d);
    return ok;
}

bool shimmy_fs_rename(const char *src, const char *dst)
{
    return rename(src, dst) == 0;
}

static FILE *open_file(const char *path, const char *mode)
{
    return fopen(path, mode);
}

#endif

FILE *shimmy_fs_open_read(const char *path)
{
#if defined(_WIN32)
    return path ? open_file(path, L"rb") : NULL;
#else
    return path ? open_file(path, "rb") : NULL;
#endif
}

typedef struct {
    const char *dir;
    char *err;
    size_t err_cap;
    bool ok;
} TreeWalk;

static bool remove_entry(const char *name, bool is_dir, void *userdata)
{
    TreeWalk *t = (TreeWalk *)userdata;
    char child[4096];
    if (!shimmy_fs_join(child, sizeof child, t->dir, name)) {
        set_err(t->err, t->err_cap, "path too long", name);
        t->ok = false;
        return false;
    }
    if (is_dir) {
        if (!shimmy_fs_remove_tree(child, t->err, t->err_cap)) {
            t->ok = false;
            return false;
        }
    } else if (!shimmy_fs_remove_file(child)) {
        set_err(t->err, t->err_cap, "cannot remove file", child);
        t->ok = false;
        return false;
    }
    return true;
}

bool shimmy_fs_remove_tree(const char *path, char *err, size_t err_cap)
{
    if (!path || !path[0])
        return false;
    if (!shimmy_fs_exists(path))
        return true;
    if (is_link(path) || !shimmy_fs_is_dir(path)) {
        if (shimmy_fs_remove_file(path))
            return true;
        set_err(err, err_cap, "cannot remove file", path);
        return false;
    }
    TreeWalk t = {path, err, err_cap, true};
    if (!shimmy_fs_list(path, remove_entry, &t)) {
        set_err(err, err_cap, "cannot list folder", path);
        return false;
    }
    if (!t.ok)
        return false;
    if (!shimmy_fs_remove_empty_dir(path)) {
        set_err(err, err_cap, "cannot remove folder", path);
        return false;
    }
    return true;
}

#if defined(_WIN32)
#define MODE_RB L"rb"
#define MODE_WB L"wb"
#else
#define MODE_RB "rb"
#define MODE_WB "wb"
#endif

long shimmy_fs_read_text(const char *path, char *out, size_t cap)
{
    if (!out || cap == 0)
        return -1;
    out[0] = '\0';
    FILE *f = open_file(path, MODE_RB);
    if (!f)
        return -1;
    size_t n = fread(out, 1, cap - 1, f);
    bool ok = !ferror(f);
    fclose(f);
    if (!ok) {
        out[0] = '\0';
        return -1;
    }
    out[n] = '\0';
    return (long)n;
}

bool shimmy_fs_read_all(const char *path, size_t max_size, uint8_t **out, size_t *out_size)
{
    if (out)
        *out = NULL;
    if (out_size)
        *out_size = 0;
    if (!path || !out || !out_size)
        return false;
    FILE *f = open_file(path, MODE_RB);
    if (!f)
        return false;
    long size = -1;
    if (fseek(f, 0, SEEK_END) == 0)
        size = ftell(f);
    if (size <= 0 || (unsigned long)size > max_size || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return false;
    }
    uint8_t *buf = (uint8_t *)malloc((size_t)size);
    bool ok = buf && fread(buf, 1, (size_t)size, f) == (size_t)size;
    fclose(f);
    if (!ok) {
        free(buf);
        return false;
    }
    *out = buf;
    *out_size = (size_t)size;
    return true;
}

long shimmy_fs_read_tail(const char *path, char *out, size_t tail_cap)
{
    if (!out || tail_cap == 0)
        return -1;
    out[0] = '\0';
    FILE *f = open_file(path, MODE_RB);
    if (!f)
        return -1;
    long want = (long)(tail_cap - 1);
    long size = fseek(f, 0, SEEK_END) == 0 ? ftell(f) : -1;
    if (size < 0 || fseek(f, size > want ? size - want : 0, SEEK_SET) != 0) {
        fclose(f);
        return -1;
    }
    size_t n = fread(out, 1, tail_cap - 1, f);
    bool ok = !ferror(f);
    fclose(f);
    if (!ok) {
        out[0] = '\0';
        return -1;
    }
    out[n] = '\0';
    return (long)n;
}

bool shimmy_fs_write(const char *path, const void *data, size_t len, char *err, size_t err_cap)
{
    FILE *f = open_file(path, MODE_WB);
    if (!f) {
        set_err(err, err_cap, "cannot create file", path);
        return false;
    }
    bool ok = fwrite(data, 1, len, f) == len;
    if (fclose(f) != 0)
        ok = false;
    if (!ok)
        set_err(err, err_cap, "cannot write file", path);
    return ok;
}

#if defined(_WIN32)

bool shimmy_fs_copy_file(const char *src, const char *dst, char *err, size_t err_cap)
{
    wchar_t ws[MAX_PATH * 4];
    wchar_t wd[MAX_PATH * 4];
    if (widen(src, ws, MAX_PATH * 4) && widen(dst, wd, MAX_PATH * 4) && CopyFileW(ws, wd, FALSE))
        return true;
    set_err(err, err_cap, "cannot copy file", src);
    return false;
}

#else

bool shimmy_fs_copy_file(const char *src, const char *dst, char *err, size_t err_cap)
{
    FILE *in = open_file(src, MODE_RB);
    struct stat st;
    if (!in || fstat(fileno(in), &st) != 0 || S_ISDIR(st.st_mode)) {
        if (in)
            fclose(in);
        set_err(err, err_cap, "cannot read file", src);
        return false;
    }
    FILE *out = open_file(dst, MODE_WB);
    if (!out) {
        fclose(in);
        set_err(err, err_cap, "cannot create file", dst);
        return false;
    }
    char buf[65536];
    bool ok = true;
    size_t n;
    while (ok && (n = fread(buf, 1, sizeof buf, in)) > 0)
        ok = fwrite(buf, 1, n, out) == n;
    ok = ok && !ferror(in) && fchmod(fileno(out), st.st_mode & 0777) == 0;
    fclose(in);
    if (fclose(out) != 0)
        ok = false;
    if (!ok)
        set_err(err, err_cap, "cannot copy file", src);
    return ok;
}

#endif
