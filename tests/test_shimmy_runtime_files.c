/* SPDX-License-Identifier: MIT */
/* The file layers, the persistent folder and the settings files of the runtime on a disk in memory. */
#include "shimmy/runtime/config.h"
#include "shimmy/runtime/files.h"
#include "disk.h"
#include "must_format.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(expr)                                                                                \
    do {                                                                                           \
        if (!(expr)) {                                                                             \
            (void)fprintf(stderr, "%d failed %s\n", __LINE__, #expr);                                    \
            exit(1);                                                                               \
        }                                                                                          \
    } while (0)

enum { NODES = 32, TEXT = 256, PATH = 128, FD_BASE = 10 };

typedef enum { ABSENT, FOLDER, PLAIN, LINK } Kind;

typedef struct {
    Kind kind;
    char path[PATH];
    char text[TEXT];
} Node;

static Node g_nodes[NODES];
static bool g_no_replace;

static Node *find(const char *path)
{
    for (size_t i = 0; i < NODES; ++i) {
        if (g_nodes[i].kind != ABSENT && strcmp(g_nodes[i].path, path) == 0) {
            return &g_nodes[i];
        }
    }
    return NULL;
}

static Node *make(const char *path, Kind kind, const char *text)
{
    Node *n = find(path);
    for (size_t i = 0; !n && i < NODES; ++i) {
        n = g_nodes[i].kind == ABSENT ? &g_nodes[i] : NULL;
    }
    CHECK(n);
    n->kind = kind;
    must_format(n->path, sizeof n->path, "%s", path);
    must_format(n->text, sizeof n->text, "%s", text);
    return n;
}

/* A new name needs its parent folder. A name with no '/' lies in the current folder. */
static bool has_parent(const char *path)
{
    const char *slash = strrchr(path, '/');
    if (!slash) {
        return true;
    }
    char parent[PATH];
    must_format(parent, sizeof parent, "%.*s", (int)(slash - path), path);
    const Node *n = find(parent);
    return n && n->kind == FOLDER;
}

static FILE *disk_open_stream(const char *path, const char *mode)
{
    Node *n = find(path);
    if (mode[0] == 'r') {
        return n && n->kind == PLAIN ? fmemopen(n->text, strlen(n->text), "r") : NULL;
    }
    if (!has_parent(path) || (n && n->kind == FOLDER)) {
        return NULL;
    }
    n = make(path, PLAIN, "");
    return fmemopen(n->text, sizeof n->text, "w");
}

static bool disk_replace(const char *from, const char *to)
{
    Node *src = find(from);
    if (!src || g_no_replace) {
        return false;
    }
    make(to, src->kind, src->text);
    src->kind = ABSENT;
    return true;
}

static bool disk_discard(const char *path)
{
    Node *n = find(path);
    if (!n) {
        return false;
    }
    n->kind = ABSENT;
    return true;
}

static int disk_open_root(const char *dir)
{
    const Node *n = find(dir);
    return n && n->kind == FOLDER ? FD_BASE + (int)(n - g_nodes) : -1;
}

static int disk_open_below(int dir, const char *name, bool folder)
{
    char path[PATH];
    must_format(path, sizeof path, "%s/%s", g_nodes[dir - FD_BASE].path, name);
    const Node *n = find(path);
    if (!n || n->kind == LINK || (folder && n->kind != FOLDER)) {
        return -1;
    }
    return FD_BASE + (int)(n - g_nodes);
}

static bool disk_is_file(int fd)
{
    return g_nodes[fd - FD_BASE].kind == PLAIN;
}

static FILE *disk_stream_of(int fd)
{
    Node *n = &g_nodes[fd - FD_BASE];
    return fmemopen(n->text, strlen(n->text), "r");
}

static void disk_close_fd(int fd)
{
    (void)fd;
}

static bool disk_make_folder(const char *path)
{
    const Node *n = find(path);
    if (n) {
        return n->kind == FOLDER;
    }
    if (!has_parent(path)) {
        return false;
    }
    make(path, FOLDER, "");
    return true;
}

static const ShimmyRuntimeDisk k_disk = {
    .open_stream = disk_open_stream,
    .replace = disk_replace,
    .discard = disk_discard,
    .open_root = disk_open_root,
    .open_below = disk_open_below,
    .is_file = disk_is_file,
    .stream_of = disk_stream_of,
    .close_fd = disk_close_fd,
    .make_folder = disk_make_folder,
};

static void expect(const ShimmyFiles *files, int ch)
{
    FILE *f = shimmy_files_open(files, "asset");
    CHECK(f && fgetc(f) == ch);
    must_close(f);
}

static void layers(void)
{
    static const char *const k_mods[] = {"mod"};
    ShimmyFiles files = {"base", "user", k_mods, 1};
    static const char *const k_dirs[] = {"base", "user", "mod"};
    static const char *const k_bodies[] = {"0", "1", "2"};
    for (int i = 0; i < 3; i++) {
        make(k_dirs[i], FOLDER, "");
        char path[PATH];
        must_format(path, sizeof path, "%s/asset", k_dirs[i]);
        make(path, PLAIN, k_bodies[i]);
    }
    expect(&files, '2');
    files.count = 0;
    expect(&files, '1');
    files.user = NULL;
    expect(&files, '0');
    CHECK(!shimmy_files_open(&files, "../user/asset"));
    CHECK(!shimmy_files_open(&files, "..\\user\\asset"));
    CHECK(!shimmy_files_open(&files, "/asset"));
    CHECK(!shimmy_files_open(&files, "C:asset"));
    make("base/link", LINK, "");
    make("base/link/asset", PLAIN, "9");
    CHECK(!shimmy_files_open(&files, "link/asset"));
}

static void config(void)
{
    ShimmySetting s[] = {{"enabled", SHIMMY_BOOL, {.boolean = true}},
                         {"count", SHIMMY_INT, {.integer = -12}},
                         {"gain", SHIMMY_FLOAT, {.number = .375f}},
                         {"name", SHIMMY_STRING, {.string = "A = B"}}};
    /* The path form replaces the file whole and leaves no temporary file. */
    s[1].value.integer = 5;
    CHECK(shimmy_config_save_path("saved", s, 4));
    s[1].value.integer = 6;
    CHECK(shimmy_config_save_path("saved", s, 4));
    s[1].value.integer = 0;
    CHECK(shimmy_config_load_path("saved", s, 4) && s[1].value.integer == 6);
    CHECK(!find("saved.tmp"));
    /* A save that fails keeps the earlier file. */
    s[2].value.number = INFINITY;
    CHECK(!shimmy_config_save_path("saved", s, 4));
    CHECK(!find("saved.tmp"));
    CHECK(shimmy_config_load_path("saved", s, 4) && s[1].value.integer == 6 && s[2].value.number == .375f);
    g_no_replace = true;
    s[1].value.integer = 9;
    CHECK(!shimmy_config_save_path("saved", s, 4) && !find("saved.tmp"));
    g_no_replace = false;
    CHECK(shimmy_config_load_path("saved", s, 4) && s[1].value.integer == 6);
    CHECK(!shimmy_config_load_path("missing", s, 4) && s[1].value.integer == 6);
    CHECK(!shimmy_config_save_path("absent/saved", s, 4));
}

static void on_upload(void *arg, const char *path, uint64_t size)
{
    CHECK(!strcmp(path, "persist/inbox/sample.bin") && size == 12);
    ++*(int *)arg;
}

static void persist(void)
{
    CHECK(shimmy_files_persist_mount("persist"));
    CHECK(shimmy_files_persist_mount("persist"));
    CHECK(find("persist/inbox") && find("persist/inbox")->kind == FOLDER);
    CHECK(!shimmy_files_persist_mount(NULL) && !shimmy_files_persist_mount(""));
    CHECK(!shimmy_files_persist_mount("absent/below"));
    /* A file in the place of a folder is refused. */
    make("settings", PLAIN, "");
    CHECK(!shimmy_files_persist_mount("settings"));
    make("blocked", FOLDER, "");
    make("blocked/inbox", PLAIN, "");
    CHECK(!shimmy_files_persist_mount("blocked"));

    int uploads = 0;
    shimmy_files_on_upload(on_upload, &uploads);
    shimmy_files_upload_done("persist/inbox/sample.bin", 12);
    CHECK(uploads == 1);
    shimmy_files_on_upload(NULL, NULL);
    shimmy_files_upload_done("persist/inbox/sample.bin", 12);
    CHECK(uploads == 1);
}

int main(void)
{
    shimmy_runtime_disk_use(&k_disk);
    layers();
    config();
    persist();
    shimmy_runtime_disk_use(NULL);
    return 0;
}
