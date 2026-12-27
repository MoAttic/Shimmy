/* SPDX-License-Identifier: MIT */
#include "memfs.h"
#include "must_alloc.h"

#include "shimmy_fs.h"
#include "must_format.h"

#include <errno.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { PATH_CAP = 4096, MAX_LINKS = 8 };

typedef struct {
    char *path; /* Absolute, one '/' between names and none at the end. */
    ShimmyFsKind kind;
    uint8_t *data; /* The bytes of a file, or the NUL terminated target of a link. */
    size_t len;
    bool executable;
} Node;

static Node *g_nodes;
static size_t g_count;
static size_t g_cap;
/* The wizard installs on a worker thread while its window reads the same folder. */
static atomic_flag g_lock = ATOMIC_FLAG_INIT;

static void lock(void)
{
    while (atomic_flag_test_and_set(&g_lock)) {
    }
}

static void unlock(void)
{
    atomic_flag_clear(&g_lock);
}

static void *must(void *p)
{
    if (!p) {
        (void)fprintf(stderr, "memfs: out of memory\n");
        exit(2);
    }
    return p;
}

static char *copy_text(const char *s)
{
    size_t len = strlen(s) + 1;
    return (char *)memcpy(must(malloc(len)), s, len);
}

static bool is_sep(char c)
{
#if defined(_WIN32)
    return c == '/' || c == '\\';
#else
    return c == '/';
#endif
}

/* "/" and "C:" are always there. Their clean forms are "" and "C:". */
static bool is_top(const char *clean)
{
    return clean[0] == '\0' || (clean[1] == ':' && clean[2] == '\0');
}

static bool clean_path(const char *in, char *out)
{
    size_t n = 0;
    for (; *in; ++in) {
        if (is_sep(*in) && n > 0 && out[n - 1] == '/') {
            continue;
        }
        if (n + 1 >= PATH_CAP) {
            return false;
        }
        out[n++] = is_sep(*in) ? '/' : *in;
    }
    while (n > 0 && out[n - 1] == '/') {
        --n;
    }
    out[n] = '\0';
    return true;
}

static Node *find(const char *clean)
{
    for (size_t i = 0; i < g_count; ++i) {
        if (strcmp(g_nodes[i].path, clean) == 0) {
            return &g_nodes[i];
        }
    }
    return NULL;
}

static ShimmyFsKind kind_of(const char *clean)
{
    const Node *n = find(clean);
    return is_top(clean) ? SHIMMY_FS_DIR : n ? n->kind : SHIMMY_FS_ABSENT;
}

/* Cleans in and replaces each link on the way by its target. The last name is replaced only with
 * follow_last. False when the path is too long or the links run in a circle. */
static bool resolve(const char *in, bool follow_last, char *out)
{
    if (!clean_path(in, out)) {
        return false;
    }
    int links = 0;
    size_t at = 0;
    while (out[at]) {
        size_t end = at + 1;
        while (out[end] && out[end] != '/') {
            ++end;
        }
        bool last = out[end] == '\0';
        char rest[PATH_CAP];
        must_format(rest, sizeof rest, "%s", out + end);
        out[end] = '\0';
        const Node *n = find(out);
        if (!n || n->kind != SHIMMY_FS_LINK || (last && !follow_last)) {
            must_format(out + end, PATH_CAP - end, "%s", rest);
            at = end;
            continue;
        }
        const char *target = (const char *)n->data;
        bool absolute = is_sep(target[0]) || (target[0] && target[1] == ':');
        out[at] = '\0';
        char joined[3 * PATH_CAP];
        must_format(joined, sizeof joined, "%s%s%s%s", absolute ? "" : out, absolute ? "" : "/", target, rest);
        if (++links > MAX_LINKS || !clean_path(joined, out)) {
            return false;
        }
        at = 0;
    }
    return true;
}

/* Resolves path up to its last name and answers whether the folder above it exists. */
static bool resolve_new(const char *path, bool follow_last, char *out)
{
    if (!resolve(path, follow_last, out) || is_top(out)) {
        return false;
    }
    char *slash = strrchr(out, '/');
    if (!slash) {
        return false;
    }
    *slash = '\0';
    bool ok = kind_of(out) == SHIMMY_FS_DIR;
    *slash = '/';
    return ok;
}

static Node *add(const char *clean, ShimmyFsKind kind)
{
    if (g_count == g_cap) {
        g_cap = g_cap ? g_cap * 2 : 64;
        g_nodes = (Node *)must(realloc(g_nodes, g_cap * sizeof *g_nodes));
    }
    Node *n = g_nodes ? &g_nodes[g_count++] : NULL;
    if (!n) {
        abort();
    }
    memset(n, 0, sizeof *n);
    n->path = copy_text(clean);
    n->kind = kind;
    return n;
}

static void drop(Node *n)
{
    if (!n || !g_nodes) {
        abort();
    }
    free(n->path);
    free(n->data);
    *n = g_nodes[--g_count];
}

/* The name of path when it lies right inside dir, else NULL. */
static const char *name_inside(const char *path, const char *dir)
{
    size_t len = strlen(dir);
    if (strncmp(path, dir, len) != 0 || path[len] != '/' || strchr(path + len + 1, '/')) {
        return NULL;
    }
    return path + len + 1;
}

static bool is_empty(const char *clean)
{
    for (size_t i = 0; i < g_count; ++i) {
        if (name_inside(g_nodes[i].path, clean)) {
            return false;
        }
    }
    return true;
}

static ShimmyFsKind mem_kind(const char *path)
{
    char p[PATH_CAP];
    lock();
    ShimmyFsKind kind = resolve(path, false, p) ? kind_of(p) : SHIMMY_FS_ABSENT;
    unlock();
    return kind;
}

static bool mem_is_dir(const char *path)
{
    char p[PATH_CAP];
    lock();
    bool dir = resolve(path, true, p) && kind_of(p) == SHIMMY_FS_DIR;
    unlock();
    return dir;
}

static int mem_make_dir(const char *path)
{
    char p[PATH_CAP];
    int cause = 0;
    lock();
    if (!resolve(path, true, p)) {
        cause = ENAMETOOLONG;
    } else if (kind_of(p) != SHIMMY_FS_ABSENT) {
        cause = kind_of(p) == SHIMMY_FS_DIR ? 0 : ENOTDIR;
    } else if (!resolve_new(path, true, p)) {
        cause = ENOENT;
    } else {
        add(p, SHIMMY_FS_DIR);
    }
    unlock();
    return cause;
}

static bool mem_remove_file(const char *path)
{
    char p[PATH_CAP];
    lock();
    bool gone = false;
    if (resolve(path, false, p)) {
        ShimmyFsKind kind = kind_of(p);
        if (kind == SHIMMY_FS_FILE || kind == SHIMMY_FS_LINK) {
            drop(find(p));
        }
        gone = kind != SHIMMY_FS_DIR;
    }
    unlock();
    return gone;
}

static bool mem_remove_dir(const char *path)
{
    char p[PATH_CAP];
    lock();
    bool gone = false;
    if (resolve(path, false, p)) {
        ShimmyFsKind kind = kind_of(p);
        gone = kind == SHIMMY_FS_ABSENT || (kind == SHIMMY_FS_DIR && !is_top(p) && is_empty(p));
        if (gone && kind == SHIMMY_FS_DIR) {
            drop(find(p));
        }
    }
    unlock();
    return gone;
}

static bool mem_move(const char *src, const char *dst)
{
    char from[PATH_CAP];
    char to[PATH_CAP];
    lock();
    bool ok = resolve(src, false, from) && find(from) && resolve_new(dst, false, to);
    ShimmyFsKind there = ok ? kind_of(to) : SHIMMY_FS_ABSENT;
    if (ok && there != SHIMMY_FS_ABSENT && strcmp(from, to) != 0) {
        ok = there != SHIMMY_FS_DIR && kind_of(from) != SHIMMY_FS_DIR;
        if (ok) {
            drop(find(to));
        }
    }
    size_t len = strlen(from);
    for (size_t i = 0; ok && i < g_count; ++i) {
        Node *n = &g_nodes[i];
        if (strncmp(n->path, from, len) != 0 || (n->path[len] != '\0' && n->path[len] != '/')) {
            continue;
        }
        char moved[2 * PATH_CAP];
        must_format(moved, sizeof moved, "%s%s", to, n->path + len);
        free(n->path);
        n->path = copy_text(moved);
    }
    unlock();
    return ok;
}

typedef struct {
    char *name;
    bool is_dir;
} Entry;

static bool mem_list(const char *dir, ShimmyFsEntryFn fn, void *userdata)
{
    char p[PATH_CAP];
    lock();
    ShimmyFsKind kind = resolve(dir, true, p) ? kind_of(p) : SHIMMY_FS_ABSENT;
    /* The callback may remove what it sees, so it runs on a copy of the names. */
    Entry *entries = (Entry *)must_alloc((g_count + 1) * sizeof *entries);
    size_t count = 0;
    for (size_t i = 0; kind == SHIMMY_FS_DIR && i < g_count; ++i) {
        const char *name = name_inside(g_nodes[i].path, p);
        if (name) {
            entries[count++] = (Entry){copy_text(name), g_nodes[i].kind == SHIMMY_FS_DIR};
        }
    }
    unlock();
    bool more = true;
    for (size_t i = 0; i < count; ++i) {
        more = more && fn(entries[i].name, entries[i].is_dir, userdata);
        free(entries[i].name);
    }
    free(entries);
    return kind == SHIMMY_FS_DIR || kind == SHIMMY_FS_ABSENT;
}

/* The file that path leads to, or NULL. */
static Node *find_file(const char *path)
{
    char p[PATH_CAP];
    Node *n = resolve(path, true, p) ? find(p) : NULL;
    return n && n->kind == SHIMMY_FS_FILE ? n : NULL;
}

static int64_t mem_size(const char *path)
{
    lock();
    const Node *n = find_file(path);
    int64_t size = n ? (int64_t)n->len : -1;
    unlock();
    return size;
}

static int64_t mem_read(const char *path, bool tail, void *out, size_t cap)
{
    lock();
    const Node *n = find_file(path);
    int64_t got = -1;
    if (n) {
        size_t len = n->len < cap ? n->len : cap;
        if (len > 0) {
            memcpy(out, n->data + (tail ? n->len - len : 0), len);
        }
        got = (int64_t)len;
    }
    unlock();
    return got;
}

static bool mem_write(const char *path, const void *data, size_t len, bool executable)
{
    char p[PATH_CAP];
    lock();
    bool ok = resolve_new(path, true, p) && kind_of(p) != SHIMMY_FS_DIR;
    if (ok) {
        Node *n = find(p);
        if (!n) {
            n = add(p, SHIMMY_FS_FILE);
        }
        free(n->data);
        n->data = (uint8_t *)must_alloc(len + 1);
        if (len > 0) {
            memcpy(n->data, data, len);
        }
        n->len = len;
        n->executable = n->executable || executable;
    }
    unlock();
    return ok;
}

static const ShimmyFsOps g_memfs = {
    .kind = mem_kind,
    .is_dir = mem_is_dir,
    .make_dir = mem_make_dir,
    .remove_file = mem_remove_file,
    .remove_dir = mem_remove_dir,
    .move = mem_move,
    .list = mem_list,
    .size = mem_size,
    .read = mem_read,
    .write = mem_write,
};

void memfs_start(void)
{
    shimmy_fs_use(&g_memfs);
    mem_make_dir(MEMFS_ROOT);
}

void memfs_stop(void)
{
    shimmy_fs_use(&shimmy_fs_system);
    while (g_count > 0) {
        drop(&g_nodes[g_count - 1]);
    }
    free(g_nodes);
    g_nodes = NULL;
    g_cap = 0;
}

bool memfs_link(const char *target, const char *path)
{
    char p[PATH_CAP];
    lock();
    bool ok = resolve_new(path, false, p) && kind_of(p) == SHIMMY_FS_ABSENT;
    if (ok) {
        Node *n = add(p, SHIMMY_FS_LINK);
        n->data = (uint8_t *)copy_text(target);
        n->len = strlen(target);
    }
    unlock();
    return ok;
}

bool memfs_is_executable(const char *path)
{
    lock();
    const Node *n = find_file(path);
    bool executable = n && n->executable;
    unlock();
    return executable;
}
