/* SPDX-License-Identifier: MIT */
/* Build time packer for compressed payloads.
 *   shimmy_payload pack <in> <out.gz>          compress a file into a deterministic gzip stream
 *   shimmy_payload unpack <in.gz> <out> [max]  verify and inflate it (max bytes, default 2 GiB)
 * The game or installer embeds <out.gz> and calls shimmy_payload_decompress at run time. */

#include "shimmy/payload.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int read_all(const char *path, uint8_t **data, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "shimmy_payload: cannot open '%s'\n", path);
        return 0;
    }
    size_t cap = 1u << 20;
    size_t n = 0;
    uint8_t *buf = (uint8_t *)malloc(cap);
    while (buf) {
        size_t got = fread(buf + n, 1, cap - n, f);
        n += got;
        if (n < cap)
            break;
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
    fclose(f);
    if (!buf || bad) {
        free(buf);
        fprintf(stderr, "shimmy_payload: cannot read '%s'\n", path);
        return 0;
    }
    *data = buf;
    *len = n;
    return 1;
}

static int write_all(const char *path, const uint8_t *data, size_t len)
{
    FILE *f = fopen(path, "wb");
    if (!f) {
        fprintf(stderr, "shimmy_payload: cannot write '%s'\n", path);
        return 0;
    }
    int ok = len == 0 || fwrite(data, 1, len, f) == len;
    if (fclose(f) != 0)
        ok = 0;
    if (!ok)
        fprintf(stderr, "shimmy_payload: write failed for '%s'\n", path);
    return ok;
}

int main(int argc, char **argv)
{
    if (argc < 4 || (strcmp(argv[1], "pack") != 0 && strcmp(argv[1], "unpack") != 0)) {
        fprintf(stderr, "Usage: shimmy_payload pack <in> <out.gz> | unpack <in.gz> <out> [max-bytes]\n");
        return 2;
    }
    uint8_t *in = NULL;
    size_t in_len = 0;
    if (!read_all(argv[2], &in, &in_len))
        return 1;
    uint8_t *out = NULL;
    size_t out_len = 0;
    ShimmyPayloadStatus st;
    if (strcmp(argv[1], "pack") == 0) {
        st = shimmy_payload_compress(in, in_len, &out, &out_len);
    } else {
        size_t max = argc > 4 ? (size_t)strtoull(argv[4], NULL, 10) : (size_t)0x7FFFFFFFu;
        st = shimmy_payload_decompress(in, in_len, max, &out, &out_len);
    }
    free(in);
    if (st != SHIMMY_PAYLOAD_OK) {
        fprintf(stderr, "shimmy_payload: %s: %s\n", argv[1], shimmy_payload_status_string(st));
        return 1;
    }
    int ok = write_all(argv[3], out, out_len);
    if (ok && strcmp(argv[1], "pack") == 0)
        printf("shimmy_payload: %zu bytes -> %zu bytes\n", in_len, out_len);
    shimmy_payload_free(out);
    return ok ? 0 : 1;
}
