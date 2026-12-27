/* SPDX-License-Identifier: MIT */
/* The command line of the payload packer, with the files it touches passed in. */
#ifndef SHIMMY_PAYLOAD_CLI_H
#define SHIMMY_PAYLOAD_CLI_H

#include <stddef.h>
#include <stdint.h>

/** The file calls of the payload packer. */
typedef struct {
    /* Reads a whole file into memory the caller frees. Answers 0 after saying why. */
    int (*read_all)(const char *path, uint8_t **data, size_t *len);
    /* Writes a whole file, leaving none when the write fails. Answers 0 after saying why. */
    int (*write_all)(const char *path, const uint8_t *data, size_t len);
} ShimmyPayloadFiles;

/** Runs `pack <in> <out.gz>` or `unpack <in.gz> <out> [max-bytes]` and answers the exit code. */
int shimmy_payload_cli(int argc, char **argv, const ShimmyPayloadFiles *files);

#endif
