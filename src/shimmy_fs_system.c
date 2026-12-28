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

/** The longest wide or UTF-8 path this file handles. */
enum { WIDE_PATH_CHARS = MAX_PATH * 4 };

/** Converts a UTF-8 path for the Windows calls. */
static bool widen(const char *src, wchar_t *dst, int cap)
{
    return MultiByteToWideChar(CP_UTF8, 0, src, -1, dst, cap) > 0;
}

/** Converts a Windows name back to UTF-8. */
static bool narrow(const wchar_t *src, char *dst, int cap)
{
    return WideCharToMultiByte(CP_UTF8, 0, src, -1, dst, cap, NULL, NULL) > 0;
}

/** Answers what is at path, without following a link. */
static ShimmyFsKind system_kind(const char *path)
{
    wchar_t w[WIDE_PATH_CHARS];
    if (!widen(path, w, WIDE_PATH_CHARS)) {
        return SHIMMY_FS_ABSENT;
    }
    DWORD a = GetFileAttributesW(w);
    if (a == INVALID_FILE_ATTRIBUTES) {
        return SHIMMY_FS_ABSENT;
    }
    if (a & FILE_ATTRIBUTE_REPARSE_POINT) {
        return SHIMMY_FS_LINK;
    }
    return (a & FILE_ATTRIBUTE_DIRECTORY) ? SHIMMY_FS_DIR : SHIMMY_FS_FILE;
}

/** Tells whether path is a folder or a link to one. */
static bool system_is_dir(const char *path)
{
    wchar_t w[WIDE_PATH_CHARS];
    if (!widen(path, w, WIDE_PATH_CHARS)) {
        return false;
    }
    DWORD a = GetFileAttributesW(w);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

/** Makes one folder. Answers 0 when a folder is there afterwards, else an errno. */
static int system_make_dir(const char *path)
{
    wchar_t w[WIDE_PATH_CHARS];
    if (!widen(path, w, WIDE_PATH_CHARS)) {
        return EILSEQ;
    }
    if (_wmkdir(w) == 0) {
        return 0;
    }
    int cause = errno;
    if (system_is_dir(path)) {
        return 0;
    }
    return cause == EEXIST ? ENOTDIR : cause;
}

/** Removes one file or link. */
static bool system_remove_file(const char *path)
{
    wchar_t w[WIDE_PATH_CHARS];
    if (!widen(path, w, WIDE_PATH_CHARS)) {
        return false;
    }
    DWORD a = GetFileAttributesW(w);
    if (a == INVALID_FILE_ATTRIBUTES) {
        return true;
    }
    if (a & FILE_ATTRIBUTE_READONLY) {
        SetFileAttributesW(w, a & ~(DWORD)FILE_ATTRIBUTE_READONLY);
    }
    /* A junction or folder link is a folder to Windows. This removes the link, never its target. */
    bool folder = (a & FILE_ATTRIBUTE_DIRECTORY) != 0;
    if (folder && (a & FILE_ATTRIBUTE_REPARSE_POINT)) {
        return RemoveDirectoryW(w) || GetFileAttributesW(w) == INVALID_FILE_ATTRIBUTES;
    }
    return DeleteFileW(w) || GetFileAttributesW(w) == INVALID_FILE_ATTRIBUTES;
}

/** Removes one empty folder. */
static bool system_remove_dir(const char *path)
{
    wchar_t w[WIDE_PATH_CHARS];
    if (!widen(path, w, WIDE_PATH_CHARS)) {
        return false;
    }
    return RemoveDirectoryW(w) || GetFileAttributesW(w) == INVALID_FILE_ATTRIBUTES;
}

/** Moves src to dst and replaces a file that is there. */
static bool system_move(const char *src, const char *dst)
{
    wchar_t ws[WIDE_PATH_CHARS];
    wchar_t wd[WIDE_PATH_CHARS];
    return widen(src, ws, WIDE_PATH_CHARS) && widen(dst, wd, WIDE_PATH_CHARS) &&
           MoveFileExW(ws, wd, MOVEFILE_REPLACE_EXISTING);
}

/** Hands every name in dir to fn until it says stop. */
static bool system_list(const char *dir, ShimmyFsEntryFn fn, void *userdata)
{
    char pattern[WIDE_PATH_CHARS];
    wchar_t wpat[WIDE_PATH_CHARS];
    if (!shimmy_fs_join(pattern, sizeof pattern, dir, "*") || !widen(pattern, wpat, WIDE_PATH_CHARS)) {
        return false;
    }
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(wpat, &fd);
    if (h == INVALID_HANDLE_VALUE) {
        DWORD cause = GetLastError();
        return cause == ERROR_FILE_NOT_FOUND || cause == ERROR_PATH_NOT_FOUND;
    }
    bool ok = true;
    bool stopped = false;
    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) {
            continue;
        }
        char name[WIDE_PATH_CHARS];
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
    if (!stopped && GetLastError() != ERROR_NO_MORE_FILES) {
        ok = false;
    }
    FindClose(h);
    return ok;
}

/** Opens a file for reading bytes. */
static FILE *open_read(const char *path)
{
    wchar_t w[WIDE_PATH_CHARS];
    return widen(path, w, WIDE_PATH_CHARS) ? _wfopen(w, L"rb") : NULL;
}

/** Opens a file for writing bytes. */
static FILE *open_write(const char *path)
{
    wchar_t w[WIDE_PATH_CHARS];
    return widen(path, w, WIDE_PATH_CHARS) ? _wfopen(w, L"wb") : NULL;
}

/** Windows names an executable by its extension. */
static bool mark_executable(FILE *f)
{
    (void)f;
    return true;
}

#else

/** The mode of new folders and programs, and the longest path a listing builds. */
enum { OPEN_TO_ALL_MODE = 0755, LIST_PATH_BYTES = 4096 };

/** Answers what is at path, without following a link. */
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

/** Tells whether path is a folder or a link to one. */
static bool system_is_dir(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

/** Makes one folder. Answers 0 when a folder is there afterwards, else an errno. */
static int system_make_dir(const char *path)
{
    if (mkdir(path, OPEN_TO_ALL_MODE) == 0) {
        return 0;
    }
    int cause = errno;
    if (system_is_dir(path)) {
        return 0;
    }
    return cause == EEXIST ? ENOTDIR : cause;
}

/** Removes one file or link. */
static bool system_remove_file(const char *path)
{
    return unlink(path) == 0 || errno == ENOENT;
}

/** Removes one empty folder. */
static bool system_remove_dir(const char *path)
{
    return rmdir(path) == 0 || errno == ENOENT;
}

/** Moves src to dst and replaces a file that is there. */
static bool system_move(const char *src, const char *dst)
{
    return rename(src, dst) == 0;
}

/** What a listing does with one name. */
typedef enum { ENTRY_SHOW, ENTRY_SKIP, ENTRY_FAIL } Entry;

/** Looks up one name of dir and tells whether it is a folder. */
static Entry look_up(const char *dir, const char *name, bool *is_dir)
{
    if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) {
        return ENTRY_SKIP;
    }
    char full[LIST_PATH_BYTES];
    struct stat st;
    if (!shimmy_fs_join(full, sizeof full, dir, name)) {
        return ENTRY_FAIL;
    }
    if (lstat(full, &st) != 0) {
        /* Removed since the folder was read. */
        return errno == ENOENT ? ENTRY_SKIP : ENTRY_FAIL;
    }
    *is_dir = S_ISDIR(st.st_mode);
    return ENTRY_SHOW;
}

/** Hands every name in dir to fn until it says stop. */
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
        bool is_dir = false;
        Entry entry = look_up(dir, ent->d_name, &is_dir);
        if (entry == ENTRY_FAIL) {
            ok = false;
            break;
        }
        if (entry == ENTRY_SHOW && !fn(ent->d_name, is_dir, userdata)) {
            break;
        }
    }
    closedir(d);
    return ok;
}

/** Opens a file for reading bytes. */
static FILE *open_read(const char *path)
{
    return fopen(path, "rb");
}

/** Opens a file for writing bytes. */
static FILE *open_write(const char *path)
{
    return fopen(path, "wb");
}

/** Lets a player start the file. */
static bool mark_executable(FILE *f)
{
    return fchmod(fileno(f), OPEN_TO_ALL_MODE) == 0;
}

#endif

/** Answers the size of a file in bytes, or -1. */
static int64_t system_size(const char *path)
{
    FILE *f = open_read(path);
    if (!f) {
        return -1;
    }
    int64_t size = fseek(f, 0, SEEK_END) == 0 ? ftell(f) : -1;
    return fclose(f) == 0 ? size : -1;
}

/** Moves to where the last cap bytes of a file begin. */
static bool seek_tail(FILE *f, size_t cap)
{
    int64_t size = fseek(f, 0, SEEK_END) == 0 ? ftell(f) : -1;
    if (size < 0 || cap > INT32_MAX) {
        return false;
    }
    /* Counted back from the end: fseek takes a 32 bit offset on some targets. */
    int32_t back = (int32_t)(size < (int64_t)cap ? size : (int64_t)cap);
    return fseek(f, -back, SEEK_END) == 0;
}

/** Reads up to cap bytes, the first ones or with tail the last ones. Answers the count or -1. */
static int64_t system_read(const char *path, bool tail, void *out, size_t cap)
{
    FILE *f = open_read(path);
    if (!f) {
        return -1;
    }
    bool ok = !tail || seek_tail(f, cap);
    size_t n = ok ? fread(out, 1, cap, f) : 0;
    ok = ok && !ferror(f);
    ok = fclose(f) == 0 && ok;
    return ok ? (int64_t)n : -1;
}

/** Replaces the file. */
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
