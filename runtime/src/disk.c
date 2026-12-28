/* SPDX-License-Identifier: MIT */
/* The operating system behind the ShimmyRuntimeDisk table. */
#include "disk.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <errno.h>
#include <sys/stat.h>
#endif

#ifdef _WIN32
/** Makes a folder, or finds the one that is there. */
static bool system_make_folder(const char *path)
{
    if (CreateDirectoryA(path, NULL)) {
        return true;
    }
    DWORD flags = GetFileAttributesA(path);
    return flags != INVALID_FILE_ATTRIBUTES && (flags & FILE_ATTRIBUTE_DIRECTORY);
}
#else
/** Mode of a new folder. */
enum { FOLDER_MODE = 0777 };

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

static const ShimmyRuntimeDisk k_system = {.make_folder = system_make_folder};

static const ShimmyRuntimeDisk *g_table = &k_system;

void shimmy_runtime_disk_use(const ShimmyRuntimeDisk *table)
{
    g_table = table ? table : &k_system;
}

const ShimmyRuntimeDisk *shimmy_runtime_disk(void)
{
    return g_table;
}
