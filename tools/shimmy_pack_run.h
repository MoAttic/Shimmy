/* SPDX-License-Identifier: MIT */
/* The packer of self extracting .run bundles, with the files it touches passed in. */
#ifndef SHIMMY_PACK_RUN_H
#define SHIMMY_PACK_RUN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** What a path leads to, links followed. */
typedef struct {
    bool is_dir;
    bool is_file;
    uint64_t size;
    unsigned mode; /* The permission bits. */
} ShimmyPackStat;

/** Takes one name of a folder. False stops the listing. */
typedef bool (*ShimmyPackName)(void *ctx, const char *name);

/** The file calls of the packer. */
typedef struct {
    /* False, with errno set, when nothing is there. */
    bool (*info)(const char *path, ShimmyPackStat *out);
    /* Reads the size bytes of a file. False when it cannot be read whole. */
    bool (*read)(const char *path, uint8_t *out, size_t size);
    /* Lists the names of a folder in any order, without "." and "..". */
    bool (*list)(const char *dir, ShimmyPackName each, void *ctx);
    /* Writes a program file, leaving none when the write fails. False with errno set. */
    bool (*write_program)(const char *path, const uint8_t *data, size_t len);
} ShimmyPackFiles;

/** Runs the command line of the packer and answers its exit code. */
int shimmy_pack_run(int argc, char **argv, const ShimmyPackFiles *files);

#endif
