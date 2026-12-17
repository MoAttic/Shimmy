/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_RUNTIME_FILES_H
#define SHIMMY_RUNTIME_FILES_H
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif
/* Trusted directory roots. Search mods in order, then user, then base.
 * Names use forward slashes. The caller closes a successful read. */
typedef struct {
    const char *base, *user;
    const char *const *mods;
    size_t count;
} ShimmyFiles;

FILE *shimmy_files_open(const ShimmyFiles *files, const char *name);

/* Persistent storage. Call once before the first read or write under mount_path.
 * In a browser this mounts a WASMFS OPFS backend there, so files survive a reload, and it fails
 * when OPFS is unavailable. Elsewhere it creates the folder when it is missing. */
bool shimmy_files_persist_mount(const char *mount_path);

/* Files the player drops on the web shell arrive in chunks of File.slice into
 * <mount>/inbox/<name>. The callback runs once a file is complete, on the main thread. */
typedef void (*ShimmyFileReady)(void *arg, const char *path, uint64_t size);
void shimmy_files_on_upload(ShimmyFileReady ready, void *arg);
/* The web shell calls this when it finished a file. A host may call it to simulate one. */
void shimmy_files_upload_done(const char *path, uint64_t size);
#ifdef __cplusplus
}
#endif
#endif
