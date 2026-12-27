/* SPDX-License-Identifier: MIT */
/* The command line of the payload packer. */

#include "shimmy_payload_cli.h"
#include "shimmy/payload.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/** The numeric base and the places of the arguments. */
enum { DECIMAL_BASE = 10, BASE_ARGC = 4, ARGC_WITH_MAX = 5, OUTPUT_ARG = 3 };

/* The largest size unpack writes when the caller names none. */
static const size_t DEFAULT_MAX_BYTES = 0x7FFFFFFFu;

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

int shimmy_payload_cli(int argc, char **argv, const ShimmyPayloadFiles *files)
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
    if (!files->read_all(argv[2], &in, &in_len)) {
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
    int ok = files->write_all(argv[OUTPUT_ARG], out, out_len);
    if (ok && pack) {
        printf("shimmy_payload: %zu bytes -> %zu bytes\n", in_len, out_len);
    }
    shimmy_payload_free(out);
    return ok ? 0 : 1;
}
