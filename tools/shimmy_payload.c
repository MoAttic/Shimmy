/* SPDX-License-Identifier: MIT */
/* Build time packer for compressed payloads.
 *   shimmy_payload pack <in> <out.gz>          compress a file into a deterministic gzip stream
 *   shimmy_payload unpack <in.gz> <out> [max]  verify and inflate it (max bytes, default 2 GiB)
 * The game or installer embeds <out.gz> and calls shimmy_payload_decompress at run time. */

#include "shimmy/payload.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/** The first read buffer as a shift, the numeric base and the places of the arguments. */
enum { DECIMAL_BASE = 10, BASE_ARGC = 4, ARGC_WITH_MAX = 5, OUTPUT_ARG = 3 };

static const unsigned READ_FIRST_BITS = 20u;

/* The largest size unpack writes when the caller names none. */
static const size_t DEFAULT_MAX_BYTES = 0x7FFFFFFFu;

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

/** Reads a whole decimal byte count above zero. */
static int read_max(const char *text, size_t *out)
{
    char *end = NULL;
    errno = 0;
    unsigned long long v = strtoull(text, &end, DECIMAL_BASE);
    *out = (size_t)v;
    bool digit_first = text[0] >= '0' && text[0] <= '9';
    bool parsed = !*end && !errno;
    bool fits = v != 0 && *out == v;
    if (!digit_first || !parsed || !fits) {
        (void)fprintf(stderr, "shimmy_payload: max-bytes must be a whole number above zero, not '%s'\n", text);
        return 0;
    }
    return 1;
}

/** Packs or unpacks one payload file. */
int main(int argc, char **argv)
{
    int pack = argc == BASE_ARGC && strcmp(argv[1], "pack") == 0;
    bool unpack_argc = argc == BASE_ARGC || argc == ARGC_WITH_MAX;
    int unpack = unpack_argc && strcmp(argv[1], "unpack") == 0;
    if (!pack && !unpack) {
        (void)fprintf(stderr, "Usage: shimmy_payload pack <in> <out.gz> | unpack <in.gz> <out> [max-bytes]\n");
        return 2;
    }
    size_t max = DEFAULT_MAX_BYTES;
    if (argc == ARGC_WITH_MAX && !read_max(argv[BASE_ARGC], &max)) {
        return 2;
    }
    uint8_t *in = NULL;
    size_t in_len = 0;
    if (!read_all(argv[2], &in, &in_len)) {
        return 1;
    }
    uint8_t *out = NULL;
    size_t out_len = 0;
    ShimmyPayloadStatus st;
    if (pack) {
        st = shimmy_payload_compress(in, in_len, &out, &out_len);
    } else {
        st = shimmy_payload_decompress(in, in_len, max, &out, &out_len);
    }
    free(in);
    if (st != SHIMMY_PAYLOAD_OK) {
        (void)fprintf(stderr, "shimmy_payload: %s: %s\n", argv[1], shimmy_payload_status_string(st));
        return 1;
    }
    int ok = write_all(argv[OUTPUT_ARG], out, out_len);
    if (ok && pack) {
        printf("shimmy_payload: %zu bytes -> %zu bytes\n", in_len, out_len);
    }
    shimmy_payload_free(out);
    return ok ? 0 : 1;
}
