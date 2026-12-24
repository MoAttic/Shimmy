/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_FS_H
#define SHIMMY_FS_H

/* Internal file helpers shared by paths, crash and uninstall. Paths are UTF-8. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#if defined(_WIN32)
#define SHIMMY_SEP '\\'
#define SHIMMY_SEP_STR "\\"
#else
#define SHIMMY_SEP '/'
#define SHIMMY_SEP_STR "/"
#endif

/* Joins base and leaf with one separator. False when the result does not fit. */
bool shimmy_fs_join(char *out, size_t cap, const char *base, const char *leaf);

/* Removes trailing separators but keeps a root ("/" or "C:\"). */
void shimmy_fs_strip_seps(char *path);

bool shimmy_fs_exists(const char *path);
bool shimmy_fs_is_dir(const char *path);

/* Removes one file or one empty folder. True when the path is gone afterwards. */
bool shimmy_fs_remove_file(const char *path);
bool shimmy_fs_remove_empty_dir(const char *path);

/* Removes path and everything under it. Symbolic links are removed, never followed.
 * True when path is gone afterwards or never existed. */
bool shimmy_fs_remove_tree(const char *path, char *err, size_t err_cap);

/* Reads up to cap - 1 bytes into out and NUL terminates. Answers the byte count or -1. */
long shimmy_fs_read_text(const char *path, char *out, size_t cap);

/* Reads a whole file of 1 to max_size bytes into *out, which the caller frees with free().
 * Answers false with *out NULL when the file is missing, empty, larger or unreadable. */
bool shimmy_fs_read_all(const char *path, size_t max_size, uint8_t **out, size_t *out_size);

/* Reads the last tail_cap - 1 bytes of path. Answers the byte count or -1. */
long shimmy_fs_read_tail(const char *path, char *out, size_t tail_cap);

/* Writes len bytes to path, replacing it. */
bool shimmy_fs_write(const char *path, const void *data, size_t len, char *err, size_t err_cap);

/* Copies path into out. False, with out empty, when it does not fit: a cut path names another file. */
bool shimmy_fs_copy_path(char *out, size_t cap, const char *path);

/* Copies one file over dst and keeps its permission bits. */
bool shimmy_fs_copy_file(const char *src, const char *dst, char *err, size_t err_cap);

/* Opens a file for binary reading with a UTF-8 path. NULL when it cannot open. */
FILE *shimmy_fs_open_read(const char *path);

/* Moves src to dst on one volume. */
bool shimmy_fs_rename(const char *src, const char *dst);

/* True when child equals parent or lies under it. Both must be absolute and clean. */
bool shimmy_fs_path_within(const char *child, const char *parent);

/* Lists the names inside dir. The callback answers false to stop. A missing dir lists nothing and
 * answers true. Answers false when dir cannot be opened or cannot be read to its end. */
typedef bool (*ShimmyFsEntryFn)(const char *name, bool is_dir, void *userdata);
bool shimmy_fs_list(const char *dir, ShimmyFsEntryFn fn, void *userdata);

#endif
