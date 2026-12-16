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
#ifdef __cplusplus
}
#endif
#endif
