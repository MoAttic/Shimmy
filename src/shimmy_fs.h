/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_FS_H
#define SHIMMY_FS_H

/* Internal file helpers of the library. Paths are UTF-8. Every call that reaches a disk goes through
 * one ShimmyFsOps table, so a test can put a file system in memory behind the whole library. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#if defined(_WIN32)
#define SHIMMY_SEP '\\'
#define SHIMMY_SEP_STR "\\"
#else
#define SHIMMY_SEP '/'
#define SHIMMY_SEP_STR "/"
#endif

/** What a path names. */
typedef enum {
    SHIMMY_FS_ABSENT,
    SHIMMY_FS_FILE,
    SHIMMY_FS_DIR,
    SHIMMY_FS_LINK
} ShimmyFsKind;

/* The callback of a folder listing answers false to stop. A link is never listed as a folder. */
typedef bool (*ShimmyFsEntryFn)(const char *name, bool is_dir, void *userdata);

/** The calls a file system answers. No path is NULL. */
typedef struct {
    /* What path itself names. A link is not followed. */
    ShimmyFsKind (*kind)(const char *path);
    /* True for a folder and for a link to one. */
    bool (*is_dir)(const char *path);
    /* Makes one folder below a parent that exists. Answers 0 when a folder is there afterwards, else an errno. */
    int (*make_dir)(const char *path);
    /* Removes one file or link, or one empty folder. True when the path is gone afterwards. */
    bool (*remove_file)(const char *path);
    bool (*remove_dir)(const char *path);
    /* Moves src to dst on one volume and replaces a file that is there. */
    bool (*move)(const char *src, const char *dst);
    bool (*list)(const char *dir, ShimmyFsEntryFn fn, void *userdata);
    /* The size of a file in bytes, or -1. */
    int64_t (*size)(const char *path);
    /* Reads up to cap bytes, the first ones or with tail the last ones. Answers the count or -1. */
    int64_t (*read)(const char *path, bool tail, void *out, size_t cap);
    /* Replaces the file. On Linux an executable file gets mode 0755. */
    bool (*write)(const char *path, const void *data, size_t len, bool executable);
} ShimmyFsOps;

/* The files of the operating system, which every program starts with. */
extern const ShimmyFsOps shimmy_fs_system;

/** Puts ops behind every helper below. Call it before a second thread runs. */
void shimmy_fs_use(const ShimmyFsOps *ops);

/** Joins base and leaf with one separator. False when the result does not fit. */
bool shimmy_fs_join(char *out, size_t cap, const char *base, const char *leaf);

/** Removes trailing separators but keeps a root ("/" or "C:\"). */
void shimmy_fs_strip_seps(char *path);

bool shimmy_fs_exists(const char *path);
bool shimmy_fs_is_dir(const char *path);
/** Tells whether path itself is a link. */
bool shimmy_fs_is_link(const char *path);

/** Makes one folder below a parent that exists. Answers 0 when a folder is there afterwards, else an errno. */
int shimmy_fs_make_dir(const char *path);

/** Removes one file or one empty folder. True when the path is gone afterwards. */
bool shimmy_fs_remove_file(const char *path);
bool shimmy_fs_remove_empty_dir(const char *path);

/** Removes path and everything under it. Symbolic links are removed, never followed.
 * True when path is gone afterwards or never existed. */
bool shimmy_fs_remove_tree(const char *path, char *err, size_t err_cap);

/** Reads up to cap bytes from the start of path into out. Answers the byte count or -1. */
int64_t shimmy_fs_read_head(const char *path, void *out, size_t cap);

/** Reads up to cap - 1 bytes into out and NUL terminates. Answers the byte count or -1. */
int64_t shimmy_fs_read_text(const char *path, char *out, size_t cap);

/** Reads a whole file of 1 to max_size bytes into *out, which the caller frees with free().
 * Answers false with *out NULL when the file is missing, empty, larger or unreadable. */
bool shimmy_fs_read_all(const char *path, size_t max_size, uint8_t **out, size_t *out_size);

/** Reads the last tail_cap - 1 bytes of path. Answers the byte count or -1. */
int64_t shimmy_fs_read_tail(const char *path, char *out, size_t tail_cap);

/** Writes len bytes to path, replacing it. */
bool shimmy_fs_write(const char *path, const void *data, size_t len, char *err, size_t err_cap);

/** The same for a file that a player may start, which is executable on Linux. */
bool shimmy_fs_write_executable(const char *path, const void *data, size_t len, char *err, size_t err_cap);

/** Copies path into out. False, with out empty, when it does not fit: a cut path names another file. */
bool shimmy_fs_copy_path(char *out, size_t cap, const char *path);

/** Moves src to dst on one volume. */
bool shimmy_fs_rename(const char *src, const char *dst);

/** True when child equals parent or lies under it. Both must be absolute and clean. */
bool shimmy_fs_path_within(const char *child, const char *parent);

/** Lists the names inside dir. A missing dir lists nothing and answers true. Answers false when dir
 * cannot be opened or cannot be read to its end. */
bool shimmy_fs_list(const char *dir, ShimmyFsEntryFn fn, void *userdata);

#endif
