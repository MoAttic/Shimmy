/* SPDX-License-Identifier: MIT */
/* The operating system behind the ShimmyRuntimeDisk table. */
#include "disk.h"

#include <errno.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

/** Opens a stream on a file. */
static FILE *system_open_stream(const char *path, const char *mode)
{
    return fopen(path, mode);
}

/** Moves a file over another in one step. */
static bool system_replace(const char *from, const char *to)
{
#ifdef _WIN32
    return MoveFileExA(from, to, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
    return rename(from, to) == 0;
#endif
}

/** Removes a file. */
static bool system_discard(const char *path)
{
    return remove(path) == 0;
}

#ifndef _WIN32
/** Mode of a new folder. */
enum { FOLDER_MODE = 0777 };

/** Opens a folder to look below. */
static int system_open_root(const char *dir)
{
    return open(dir, O_DIRECTORY | O_RDONLY | O_CLOEXEC);
}

/** Opens one name of a folder, never through a link. */
static int system_open_below(int dir, const char *name, bool folder)
{
    return openat(dir, name, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK | (folder ? O_DIRECTORY : 0));
}

/** Tells whether a descriptor is a regular file. */
static bool system_is_file(int fd)
{
    struct stat st;
    return fstat(fd, &st) == 0 && S_ISREG(st.st_mode);
}

/** Reads a descriptor as a stream. */
static FILE *system_stream_of(int fd)
{
    return fdopen(fd, "rb");
}

/** Closes a descriptor. */
static void system_close_fd(int fd)
{
    close(fd);
}

/** Makes a folder, or finds the one that is there. */
static bool system_make_folder(const char *path)
{
    if (mkdir(path, FOLDER_MODE) == 0) {
        return true;
    }
    struct stat st;
    return errno == EEXIST && stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}
#endif

static const ShimmyRuntimeDisk k_system = {
    .open_stream = system_open_stream,
    .replace = system_replace,
    .discard = system_discard,
#ifndef _WIN32
    .open_root = system_open_root,
    .open_below = system_open_below,
    .is_file = system_is_file,
    .stream_of = system_stream_of,
    .close_fd = system_close_fd,
    .make_folder = system_make_folder,
#endif
};

static const ShimmyRuntimeDisk *g_table = &k_system;

void shimmy_runtime_disk_use(const ShimmyRuntimeDisk *table)
{
    g_table = table ? table : &k_system;
}

const ShimmyRuntimeDisk *shimmy_runtime_disk(void)
{
    return g_table;
}
