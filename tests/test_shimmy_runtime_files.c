/* SPDX-License-Identifier: MIT */
/* The persistent folder and the uploads of the runtime on a disk in memory. */
#include "shimmy/runtime/files.h"
#include "disk.h"
#include "must_format.h"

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

enum { NODES = 32, PATH = 128 };

typedef enum { ABSENT, FOLDER, PLAIN } Kind;

typedef struct {
    Kind kind;
    char path[PATH];
} Node;

static Node g_nodes[NODES];

static const Node *find(const char *path)
{
    for (size_t i = 0; i < NODES; ++i) {
        if (g_nodes[i].kind != ABSENT && strcmp(g_nodes[i].path, path) == 0) {
            return &g_nodes[i];
        }
    }
    return NULL;
}

static void make(const char *path, Kind kind)
{
    Node *n = NULL;
    for (size_t i = 0; !n && i < NODES; ++i) {
        n = g_nodes[i].kind == ABSENT ? &g_nodes[i] : NULL;
    }
    CHECK(n);
    n->kind = kind;
    must_format(n->path, sizeof n->path, "%s", path);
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

static bool disk_make_folder(const char *path)
{
    const Node *n = find(path);
    if (n) {
        return n->kind == FOLDER;
    }
    if (!has_parent(path)) {
        return false;
    }
    make(path, FOLDER);
    return true;
}

static const ShimmyRuntimeDisk k_disk = {.make_folder = disk_make_folder};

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
    make("settings", PLAIN);
    CHECK(!shimmy_files_persist_mount("settings"));
    make("blocked", FOLDER);
    make("blocked/inbox", PLAIN);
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
    persist();
    shimmy_runtime_disk_use(NULL);
    return 0;
}
