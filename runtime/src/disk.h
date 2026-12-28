/* SPDX-License-Identifier: MIT */
/* The disk call of the runtime's persistent folder. It goes through a ShimmyRuntimeDisk table, so a
 * test can put folders in memory behind it. */
#ifndef SHIMMY_RUNTIME_DISK_H
#define SHIMMY_RUNTIME_DISK_H

#include <stdbool.h>

/** The disk calls of the runtime. */
typedef struct {
    /* Makes a folder, or finds the one that is there. A file of that name is a failure. */
    bool (*make_folder)(const char *path);
} ShimmyRuntimeDisk;

/** Puts another table behind the calls. NULL puts the system back. Call it before a second thread runs. */
void shimmy_runtime_disk_use(const ShimmyRuntimeDisk *table);

/** The table in use. */
const ShimmyRuntimeDisk *shimmy_runtime_disk(void);

#endif
