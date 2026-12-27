/* SPDX-License-Identifier: MIT */
/* Build time packer for compressed payloads.
 *   shimmy_payload pack <in> <out.gz>          compress a file into a deterministic gzip stream
 *   shimmy_payload unpack <in.gz> <out> [max]  verify and inflate it (max bytes, default 2 GiB)
 * The game or installer embeds <out.gz> and calls shimmy_payload_decompress at run time. */

#include "shimmy_payload_cli.h"

#include <stdio.h>
#include <stdlib.h>

/** The first read buffer as a shift. */
static const unsigned READ_FIRST_BITS = 20u;

/** Reads a file of any size into memory the caller frees. */
static int read_all(const char *path, uint8_t **data, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        (void)fprintf(stderr, "shimmy_payload: cannot open '%s'\n", path);
        return 0;
    }
    size_t cap = 1u << READ_FIRST_BITS;
    size_t n = 0;
    uint8_t *buf = (uint8_t *)malloc(cap);
    while (buf) {
        size_t got = fread(buf + n, 1, cap - n, f);
        n += got;
        if (n < cap) {
            break;
        }
        cap *= 2u;
        uint8_t *bigger = (uint8_t *)realloc(buf, cap);
        if (!bigger) {
            free(buf);
            buf = NULL;
        } else {
            buf = bigger;
        }
    }
    int bad = ferror(f);
    bad = fclose(f) != 0 || bad;
    if (!buf || bad) {
        free(buf);
        (void)fprintf(stderr, "shimmy_payload: cannot read '%s'\n", path);
        return 0;
    }
    *data = buf;
    *len = n;
    return 1;
}

/** Writes a file and removes it when the write fails. */
static int write_all(const char *path, const uint8_t *data, size_t len)
{
    FILE *f = fopen(path, "wb");
    if (!f) {
        (void)fprintf(stderr, "shimmy_payload: cannot write '%s'\n", path);
        return 0;
    }
    int ok = len == 0 || fwrite(data, 1, len, f) == len;
    if (fclose(f) != 0) {
        ok = 0;
    }
    if (!ok) {
        (void)fprintf(stderr, "shimmy_payload: write failed for '%s'\n", path);
        if (remove(path) != 0) {
            (void)fprintf(stderr, "shimmy_payload: cannot remove '%s'\n", path);
        }
    }
    return ok;
}

/** Packs or unpacks one payload file. */
int main(int argc, char **argv)
{
    static const ShimmyPayloadFiles files = {read_all, write_all};
    return shimmy_payload_cli(argc, argv, &files);
}
