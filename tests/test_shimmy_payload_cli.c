/* SPDX-License-Identifier: MIT */
/* The command line of the payload packer on files in memory. */
#include "shimmy_payload_cli.h"
#include "shimmy_fs.h"
#include "memfs.h"
#include "must_format.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { SAMPLE_BYTES = 8192, FILE_MAX = 65536 };

static int g_failures;
static int g_checks;

static void check(int cond, const char *what)
{
    g_checks++;
    if (!cond) {
        g_failures++;
        (void)fprintf(stderr, "FAIL: %s\n", what);
    }
}

static int read_all(const char *path, uint8_t **data, size_t *len)
{
    return shimmy_fs_read_all(path, FILE_MAX, data, len) ? 1 : 0;
}

static int write_all(const char *path, const uint8_t *data, size_t len)
{
    return shimmy_fs_write(path, data, len, NULL, 0) ? 1 : 0;
}

static const ShimmyPayloadFiles k_files = {read_all, write_all};

#define SAMPLE MEMFS_ROOT "/sample.txt"
#define PACKED MEMFS_ROOT "/sample.gz"
#define AGAIN MEMFS_ROOT "/again.gz"
#define OUT MEMFS_ROOT "/sample.out"
#define BAD MEMFS_ROOT "/bad.out"

/* Runs the command line with up to four words after the program name. */
static int run(const char *a, const char *b, const char *c, const char *d)
{
    static char words[5][256];
    const char *given[] = {"shimmy_payload", a, b, c, d};
    char *argv[6] = {0};
    int argc = 0;
    for (int i = 0; i < 5 && given[i]; ++i) {
        must_format(words[i], sizeof words[i], "%s", given[i]);
        argv[argc++] = words[i];
    }
    return shimmy_payload_cli(argc, argv, &k_files);
}

static bool same_file(const char *a, const char *b)
{
    static uint8_t left[FILE_MAX];
    static uint8_t right[FILE_MAX];
    int64_t n = shimmy_fs_read_head(a, left, sizeof left);
    int64_t m = shimmy_fs_read_head(b, right, sizeof right);
    return n > 0 && n == m && memcmp(left, right, (size_t)n) == 0;
}

static void test_round_trip(void)
{
    char sample[SAMPLE_BYTES];
    for (size_t i = 0; i < sizeof sample; ++i) {
        sample[i] = (char)('a' + i % 7);
    }
    check(shimmy_fs_write(SAMPLE, sample, sizeof sample, NULL, 0), "the sample is written");
    check(run("pack", SAMPLE, PACKED, NULL) == 0 && run("pack", SAMPLE, AGAIN, NULL) == 0, "pack answers 0");
    check(same_file(PACKED, AGAIN), "packing twice gives the same bytes");
    uint8_t head[FILE_MAX];
    int64_t packed = shimmy_fs_read_head(PACKED, head, sizeof head);
    check(packed > 2 && packed < SAMPLE_BYTES && head[0] == 0x1f && head[1] == 0x8b,
          "the packed file is a smaller gzip stream");
    check(run("unpack", PACKED, OUT, NULL) == 0 && same_file(SAMPLE, OUT), "unpack gives the source back");
}

static void test_refusals(void)
{
    check(shimmy_fs_write(MEMFS_ROOT "/garbage.gz", "this is not a gzip stream\n", 26, NULL, 0), "garbage is written");
    check(run("unpack", MEMFS_ROOT "/garbage.gz", BAD, NULL) == 1, "a stream that is not gzip is refused");
    check(run("unpack", PACKED, BAD, "100") == 1, "a limit below the size is refused");
    check(run("pack", MEMFS_ROOT "/missing.bin", BAD, NULL) == 1, "a missing input is refused");
    static const char *const k_limits[] = {"abc", "12x", "-1", "0", "99999999999999999999999"};
    for (size_t i = 0; i < sizeof k_limits / sizeof k_limits[0]; ++i) {
        check(run("unpack", PACKED, BAD, k_limits[i]) == 2, "a limit that is no whole number above zero is refused");
    }
    check(run("pack", SAMPLE, BAD, "extra") == 2, "an argument too many is refused");
    check(run("squash", SAMPLE, BAD, NULL) == 2, "an unknown verb is refused");
    check(!shimmy_fs_exists(BAD), "a refused command writes no file");
}

int main(void)
{
    memfs_start();
    test_round_trip();
    test_refusals();
    memfs_stop();
    printf("test_shimmy_payload_cli: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
