/* SPDX-License-Identifier: MIT */
/* Path helpers and the file work of the library on top of one ShimmyFsOps table. */

#include "shimmy_fs.h"
#include "shimmy_format.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/** The longest path a tree removal builds, and the length of a Windows drive root. */
enum { CHILD_PATH_BYTES = 4096, DRIVE_ROOT_BYTES = 3 };

static const ShimmyFsOps *g_ops = &shimmy_fs_system;

void shimmy_fs_use(const ShimmyFsOps *ops)
{
    g_ops = ops;
}

/** Writes a cause and the path it concerns. */
static void set_err(char *err, size_t cap, const char *what, const char *path)
{
    if (err && cap) {
        shimmy_format_clip(err, cap, "%s: %s", what, path ? path : "(none)");
    }
}

/** Tells whether c separates path parts. */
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
    if (!path) {
        return;
    }
    size_t len = strlen(path);
    while (len > 1 && is_sep(path[len - 1])) {
#if defined(_WIN32)
        if (len == DRIVE_ROOT_BYTES && path[1] == ':') {
            break;
        }
#endif
        path[--len] = '\0';
    }
}

bool shimmy_fs_join(char *out, size_t cap, const char *base, const char *leaf)
{
    bool has_room = out && cap != 0;
    bool has_base = base && base[0];
    if (!has_room || !has_base || !leaf) {
        return false;
    }
    while (is_sep(*leaf)) {
        ++leaf;
    }
    size_t blen = strlen(base);
    while (blen > 1 && is_sep(base[blen - 1])) {
        --blen;
    }
    bool need_sep = !(blen > 0 && is_sep(base[blen - 1])) && leaf[0];
    int n = shimmy_format_len(out, cap, "%.*s%s%s", (int)blen, base, need_sep ? SHIMMY_SEP_STR : "", leaf);
    return n > 0 && (size_t)n < cap;
}

bool shimmy_fs_copy_path(char *out, size_t cap, const char *path)
{
    if (!out || cap == 0) {
        return false;
    }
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
    bool has_child = child && child[0];
    bool has_parent = parent && parent[0];
    if (!has_child || !has_parent) {
        return false;
    }
    size_t plen = strlen(parent);
    while (plen > 1 && is_sep(parent[plen - 1])) {
        --plen;
    }
#if defined(_WIN32)
    if (_strnicmp(child, parent, plen) != 0)
        return false;
#else
    if (strncmp(child, parent, plen) != 0) {
        return false;
    }
#endif
    char next = child[plen];
    bool root = plen > 0 && is_sep(parent[plen - 1]);
    return next == '\0' || is_sep(next) || root;
}

/** Tells whether anything is at path. */
bool shimmy_fs_exists(const char *path)
{
    return path && g_ops->kind(path) != SHIMMY_FS_ABSENT;
}

/** Tells whether path is a folder. */
bool shimmy_fs_is_dir(const char *path)
{
    return path && g_ops->is_dir(path);
}

/** Tells whether path itself is a link. */
bool shimmy_fs_is_link(const char *path)
{
    return path && g_ops->kind(path) == SHIMMY_FS_LINK;
}

int shimmy_fs_make_dir(const char *path)
{
    return path ? g_ops->make_dir(path) : EINVAL;
}

bool shimmy_fs_remove_file(const char *path)
{
    return path && g_ops->remove_file(path);
}

/** Removes one empty folder. */
bool shimmy_fs_remove_empty_dir(const char *path)
{
    return path && g_ops->remove_dir(path);
}

bool shimmy_fs_rename(const char *src, const char *dst)
{
    return src && dst && g_ops->move(src, dst);
}

bool shimmy_fs_list(const char *dir, ShimmyFsEntryFn fn, void *userdata)
{
    return dir && g_ops->list(dir, fn, userdata);
}

/** One folder being emptied. */
typedef struct {
    const char *dir;
    char *err;
    size_t err_cap;
    bool ok;
} TreeWalk;

/** Removes one name of a folder being emptied. */
static bool remove_entry(const char *name, bool is_dir, void *userdata)
{
    TreeWalk *t = (TreeWalk *)userdata;
    char child[CHILD_PATH_BYTES];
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
    if (!path || !path[0]) {
        return false;
    }
    ShimmyFsKind kind = g_ops->kind(path);
    if (kind == SHIMMY_FS_ABSENT) {
        return true;
    }
    if (kind != SHIMMY_FS_DIR) {
        if (shimmy_fs_remove_file(path)) {
            return true;
        }
        set_err(err, err_cap, "cannot remove file", path);
        return false;
    }
    TreeWalk t = {path, err, err_cap, true};
    if (!shimmy_fs_list(path, remove_entry, &t)) {
        set_err(err, err_cap, "cannot list folder", path);
        return false;
    }
    if (!t.ok) {
        return false;
    }
    if (!shimmy_fs_remove_empty_dir(path)) {
        set_err(err, err_cap, "cannot remove folder", path);
        return false;
    }
    return true;
}

/** Reads text and ends it with a NUL. */
static int64_t read_terminated(const char *path, bool tail, char *out, size_t cap)
{
    if (!out || cap == 0) {
        return -1;
    }
    int64_t n = path ? g_ops->read(path, tail, out, cap - 1) : -1;
    out[n > 0 ? n : 0] = '\0';
    return n;
}

int64_t shimmy_fs_read_head(const char *path, void *out, size_t cap)
{
    return path && out && cap ? g_ops->read(path, false, out, cap) : -1;
}

int64_t shimmy_fs_read_text(const char *path, char *out, size_t cap)
{
    return read_terminated(path, false, out, cap);
}

int64_t shimmy_fs_read_tail(const char *path, char *out, size_t tail_cap)
{
    return read_terminated(path, true, out, tail_cap);
}

bool shimmy_fs_read_all(const char *path, size_t max_size, uint8_t **out, size_t *out_size)
{
    if (out) {
        *out = NULL;
    }
    if (out_size) {
        *out_size = 0;
    }
    if (!path || !out || !out_size) {
        return false;
    }
    int64_t size = g_ops->size(path);
    if (size <= 0 || (uint64_t)size > max_size) {
        return false;
    }
    uint8_t *buf = (uint8_t *)malloc((size_t)size);
    if (!buf || g_ops->read(path, false, buf, (size_t)size) != size) {
        free(buf);
        return false;
    }
    *out = buf;
    *out_size = (size_t)size;
    return true;
}

/** Records why a write failed. */
static bool write_failed(const char *path, char *err, size_t err_cap)
{
    set_err(err, err_cap, "cannot write file", path);
    return false;
}

bool shimmy_fs_write(const char *path, const void *data, size_t len, char *err, size_t err_cap)
{
    bool written = path && g_ops->write(path, data, len, false);
    return written || write_failed(path, err, err_cap);
}

bool shimmy_fs_write_executable(const char *path, const void *data, size_t len, char *err, size_t err_cap)
{
    bool written = path && g_ops->write(path, data, len, true);
    return written || write_failed(path, err, err_cap);
}
