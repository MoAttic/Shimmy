/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_TEST_MEMFS_H
#define SHIMMY_TEST_MEMFS_H

/* A file system in memory for the unit tests. After memfs_start() no call of the library that goes
 * through shimmy_fs.h reaches a disk. It follows links and refuses what the real one refuses:
 * fs_contract.h runs the same checks on both. */

#include <stdbool.h>

/* An absolute folder that exists from the start and stands for the disk of the test. */
#if defined(_WIN32)
#define MEMFS_ROOT "C:\\memfs"
#else
#define MEMFS_ROOT "/memfs"
#endif

/* Puts an empty file system with MEMFS_ROOT behind the library. */
void memfs_start(void);

/* Frees every file and gives the library the real files back. */
void memfs_stop(void);

/* Makes a symbolic link at path that names target, which may be missing. */
bool memfs_link(const char *target, const char *path);

/* True when the library wrote path as an executable file. */
bool memfs_is_executable(const char *path);

#endif
