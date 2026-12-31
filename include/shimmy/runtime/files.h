/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_RUNTIME_FILES_H
#define SHIMMY_RUNTIME_FILES_H
#include <stdbool.h>
#include <stdint.h>

#include <motech/fs.h>

/** Persistent storage. Call once before the first read or write under mount_path. It makes the folder
 * and its inbox through fs, which the game then reads and writes with, such as motech_fs_host().
 * In a browser this first mounts a WASMFS OPFS backend there, so files survive a reload, and it fails
 * when OPFS is unavailable. */
bool shimmy_files_persist_mount(const MoTechFs *fs, const char *mount_path);

/** In a browser this downloads everything under the mount as one zip, without the inbox. The page
 * tells the player why when it cannot. Elsewhere it returns false, since the files are in plain sight. */
bool shimmy_files_export_saves(void);

/* Files the player drops on the page arrive in chunks of File.slice into
 * <mount>/inbox/<name>. The callback runs once a file is complete, on the main thread. */
typedef void (*ShimmyFileReady)(void *arg, const char *path, uint64_t size);
/** Registers the callback for completed uploads. */
void shimmy_files_on_upload(ShimmyFileReady ready, void *arg);
/** The page host calls this when it finished a file. A host may call it to simulate one. */
void shimmy_files_upload_done(const char *path, uint64_t size);
#endif
