/* SPDX-License-Identifier: MIT */
/* The disk calls of the runtime's settings and file layers. Every one goes through a
 * ShimmyRuntimeDisk table, so a test can put files in memory behind them. */
#ifndef SHIMMY_RUNTIME_DISK_H
#define SHIMMY_RUNTIME_DISK_H

#include <stdbool.h>
#include <stdio.h>

/** The disk calls of the runtime. */
typedef struct {
    FILE *(*open_stream)(const char *path, const char *mode);
    /* Moves from to path to in one step, replacing a file there. */
    bool (*replace)(const char *from, const char *to);
    bool (*discard)(const char *path);
#ifndef _WIN32
    /* A folder to look below, or -1. */
    int (*open_root)(const char *dir);
    /* One name below a folder, never through a link, or -1. */
    int (*open_below)(int dir, const char *name, bool folder);
    bool (*is_file)(int fd);
    FILE *(*stream_of)(int fd);
    void (*close_fd)(int fd);
    /* Makes a folder, or finds the one that is there. */
    bool (*make_folder)(const char *path);
#endif
} ShimmyRuntimeDisk;

/** Puts another table behind the calls. NULL puts the system back. Call it before a second thread runs. */
void shimmy_runtime_disk_use(const ShimmyRuntimeDisk *table);

/** The table in use. */
const ShimmyRuntimeDisk *shimmy_runtime_disk(void);

#endif
