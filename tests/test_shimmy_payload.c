/* SPDX-License-Identifier: MIT */
/* The compressed payload format: round trips, determinism, size, and refusal of damaged streams.
 * usage: test_shimmy_payload [<round trip bytes> <damaged streams>], small numbers without arguments. */

#include "shimmy/payload.h"
#include "must_format.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_checks;

static void check(int cond, const char *msg)
{
    g_checks++;
    if (!cond) {
        (void)fprintf(stderr, "FAIL: %s\n", msg);
        exit(1);
    }
}

static uint32_t g_rng = 12345u;

static uint32_t rnd(void)
{
    g_rng = g_rng * 1664525u + 1013904223u;
    return g_rng >> 8;
}

/* Round trips data and returns the packed size. The packed bytes stay in *packed for the caller. */
static size_t round_trip(const char *name, const uint8_t *data, size_t len, uint8_t **packed)
{
    char msg[160];
    size_t plen = 0;
    must_format(msg, sizeof msg, "%s: compress", name);
    check(shimmy_payload_compress(data, len, packed, &plen) == SHIMMY_PAYLOAD_OK, msg);
    uint8_t *back = NULL;
    size_t blen = 0;
    must_format(msg, sizeof msg, "%s: decompress", name);
    check(shimmy_payload_decompress(*packed, plen, len, &back, &blen) == SHIMMY_PAYLOAD_OK, msg);
    must_format(msg, sizeof msg, "%s: round trip is byte exact", name);
    check(blen == len && (len == 0 || memcmp(back, data, len) == 0), msg);
    shimmy_payload_free(back);
    size_t raw = 0;
    check(shimmy_payload_raw_size(*packed, plen, &raw) == SHIMMY_PAYLOAD_OK && raw == len, "raw size is announced");
    /* The same input always packs to the same bytes. */
    uint8_t *again = NULL;
    size_t alen = 0;
    check(shimmy_payload_compress(data, len, &again, &alen) == SHIMMY_PAYLOAD_OK, "compress again");
    must_format(msg, sizeof msg, "%s: output is deterministic", name);
    check(alen == plen && memcmp(again, *packed, plen) == 0, msg);
    shimmy_payload_free(again);
    return plen;
}

static void fill_text(uint8_t *p, size_t n)
{
    static const char *words[] = {"shimmy", "installer", "payload", "windows", "linux", "android", "game", "binary",
                                  "section", "compress", "inflate", "the", "of", "and", "release", "bundle"};
    size_t at = 0;
    while (at < n) {
        const char *w = words[rnd() % 16u];
        for (; *w && at < n; ++w) {
            p[at++] = (uint8_t)*w;
        }
        if (at < n) {
            p[at++] = (uint8_t)(rnd() % 9u == 0 ? '\n' : ' ');
        }
    }
}

/* From 65536 bytes on, matches reach across the whole 32 KiB window. */
static void test_round_trips(size_t n)
{
    uint8_t *packed;
    uint8_t one = 'x';
    shimmy_payload_free(NULL);
    round_trip("empty", &one, 0, &packed);
    shimmy_payload_free(packed);
    round_trip("one byte", &one, 1, &packed);
    shimmy_payload_free(packed);

    uint8_t *buf = (uint8_t *)calloc(n, 1);
    check(buf != NULL, "alloc");
    size_t p = round_trip("zeros", buf, n, &packed);
    check(p < n / 500 + 64, "zeros pack to one part in 500 and a small frame");
    shimmy_payload_free(packed);

    fill_text(buf, n);
    p = round_trip("text", buf, n, &packed);
    check(p < n / 3, "word text packs to under a third");
    /* The gzip frame: magic, deflate, mtime 0, XFL 2, OS 3. */
    static const uint8_t hdr[10] = {0x1F, 0x8B, 8, 0, 0, 0, 0, 0, 2, 3};
    check(memcmp(packed, hdr, sizeof hdr) == 0, "header is the deterministic gzip header");
    shimmy_payload_free(packed);

    for (size_t i = 0; i < n; ++i) {
        buf[i] = (uint8_t)rnd();
    }
    p = round_trip("random", buf, n, &packed);
    check(p < n + n / 100 + 64, "random data grows by under one percent");
    shimmy_payload_free(packed);

    /* Random runs between repeats: matches of every length and distance across the window. */
    for (size_t i = 0; i < n;) {
        size_t run = 1 + rnd() % 300u;
        if (i > n / 2 && rnd() % 3u == 0) {
            size_t back = 1 + rnd() % (i < 32768 ? i : 32768);
            for (size_t k = 0; k < run && i < n; ++k, ++i) {
                buf[i] = buf[i - back];
            }
        } else {
            for (size_t k = 0; k < run && i < n; ++k, ++i) {
                buf[i] = (uint8_t)(rnd() % 7u);
            }
        }
    }
    round_trip("mixed matches", buf, n, &packed);
    shimmy_payload_free(packed);

    /* A program like image: a small alphabet with long structure. */
    for (size_t i = 0; i < n; ++i) {
        buf[i] = (uint8_t)((i * i >> 7) ^ (i >> 11));
    }
    round_trip("structured", buf, n, &packed);
    shimmy_payload_free(packed);

    for (size_t len = 2; len < 40; ++len) {
        fill_text(buf, len);
        round_trip("short text", buf, len, &packed);
        shimmy_payload_free(packed);
    }
    free(buf);
}

static void test_raw_inflate(void)
{
    /* Raw deflate of "a" from a fixed Huffman block, and a stored block, written by hand. */
    static const uint8_t fixed[] = {0x4B, 0x04, 0x00};
    uint8_t out[8];
    size_t used = 0;
    size_t got = 0;
    check(shimmy_inflate_raw(fixed, sizeof fixed, &used, out, sizeof out, &got) && got == 1 && out[0] == 'a' &&
              used == 3,
          "a fixed block inflates");
    static const uint8_t stored[] = {0x01, 0x03, 0x00, 0xFC, 0xFF, 'a', 'b', 'c'};
    check(shimmy_inflate_raw(stored, sizeof stored, &used, out, sizeof out, &got) && got == 3 &&
              memcmp(out, "abc", 3) == 0,
          "a stored block inflates");
    check(!shimmy_inflate_raw(stored, sizeof stored, NULL, out, 2, &got), "output past the buffer is refused");
    check(!shimmy_inflate_raw(stored, 6, NULL, out, sizeof out, &got), "a cut stored block is refused");
    static const uint8_t bad_type[] = {0x07};
    check(!shimmy_inflate_raw(bad_type, sizeof bad_type, NULL, out, sizeof out, &got), "block type 3 is refused");
    static const uint8_t bad_nlen[] = {0x01, 0x03, 0x00, 0x00, 0x00, 'a', 'b', 'c'};
    check(!shimmy_inflate_raw(bad_nlen, sizeof bad_nlen, NULL, out, sizeof out, &got), "a bad stored length is refused");
}

static void test_refusals(size_t n, int rounds)
{
    uint8_t *data = (uint8_t *)malloc(n);
    check(data != NULL, "alloc");
    fill_text(data, n);
    uint8_t *packed;
    size_t plen = round_trip("refusal subject", data, n, &packed);
    uint8_t *out = NULL;
    size_t olen = 0;

    check(shimmy_payload_decompress(packed, plen, n - 1, &out, &olen) == SHIMMY_PAYLOAD_ERR_TOO_BIG && out == NULL,
          "a payload larger than max_out is refused before allocation");
    check(shimmy_payload_decompress(NULL, 0, n, &out, &olen) == SHIMMY_PAYLOAD_ERR_ARG, "null input is refused");

    uint8_t *bad = (uint8_t *)malloc(plen + 16);
    check(bad != NULL, "alloc");

    /* Every strict prefix of the stream is refused. */
    for (size_t cut = 0; cut < plen; cut += (cut < 64 ? 1 : 97)) {
        ShimmyPayloadStatus st = shimmy_payload_decompress(packed, cut, n, &out, &olen);
        check(st != SHIMMY_PAYLOAD_OK && out == NULL, "a truncated stream is refused");
    }
    check(shimmy_payload_decompress(packed, plen - 1, n, &out, &olen) != SHIMMY_PAYLOAD_OK, "one byte short is refused");
    check(shimmy_payload_decompress(packed, plen - 8, n, &out, &olen) != SHIMMY_PAYLOAD_OK, "no trailer is refused");

    memcpy(bad, packed, plen);
    bad[plen] = 0;
    check(shimmy_payload_decompress(bad, plen + 1, n, &out, &olen) != SHIMMY_PAYLOAD_OK,
          "a byte after the trailer is refused");

    memcpy(bad, packed, plen);
    bad[0] ^= 0xFF;
    check(shimmy_payload_decompress(bad, plen, n, &out, &olen) == SHIMMY_PAYLOAD_ERR_HEADER, "bad magic is refused");
    memcpy(bad, packed, plen);
    bad[2] = 7;
    check(shimmy_payload_decompress(bad, plen, n, &out, &olen) == SHIMMY_PAYLOAD_ERR_HEADER,
          "an unknown method is refused");

    memcpy(bad, packed, plen);
    bad[plen - 8] ^= 1;
    check(shimmy_payload_decompress(bad, plen, n, &out, &olen) == SHIMMY_PAYLOAD_ERR_CHECKSUM, "a bad CRC is refused");
    memcpy(bad, packed, plen);
    bad[plen - 4] ^= 1;
    check(shimmy_payload_decompress(bad, plen, n, &out, &olen) != SHIMMY_PAYLOAD_OK, "a wrong length is refused");

    /* A claim of a gigabyte in a tiny stream costs no allocation. */
    memcpy(bad, packed, plen);
    bad[plen - 1] = 0x40;
    check(shimmy_payload_decompress(bad, plen, (size_t)1 << 31, &out, &olen) != SHIMMY_PAYLOAD_OK && out == NULL,
          "an impossible length claim is refused");

    /* Damage anywhere in the deflate data never passes as different bytes and never crashes. */
    int refused = 0;
    for (int i = 0; i < rounds; ++i) {
        memcpy(bad, packed, plen);
        size_t at = 10 + rnd() % (plen - 19u);
        bad[at] ^= (uint8_t)(1u << (rnd() % 8u));
        if (rnd() % 4u == 0) {
            bad[10 + rnd() % (plen - 19u)] = (uint8_t)rnd();
        }
        ShimmyPayloadStatus st = shimmy_payload_decompress(bad, plen, n, &out, &olen);
        if (st == SHIMMY_PAYLOAD_OK) {
            check(olen == n && memcmp(out, data, n) == 0, "a damaged stream that passes still yields the original");
            shimmy_payload_free(out);
        } else {
            check(out == NULL, "a refused stream hands out nothing");
            refused++;
        }
    }
    check(refused > rounds - rounds / 30, "almost every damaged stream is refused");

    /* Garbage of every kind. */
    for (int i = 0; i < 500; ++i) {
        size_t glen = 1 + rnd() % 200u;
        for (size_t k = 0; k < glen; ++k) {
            bad[k % (plen + 16)] = (uint8_t)rnd();
        }
        if (i % 2 == 0) {
            bad[0] = 0x1F;
            bad[1] = 0x8B;
            bad[2] = 8;
            bad[3] = 0;
        }
        ShimmyPayloadStatus st = shimmy_payload_decompress(bad, glen, 1u << 20, &out, &olen);
        if (st == SHIMMY_PAYLOAD_OK) {
            shimmy_payload_free(out);
        }
    }
    for (int i = 0; i < 9; ++i) {
        check(*shimmy_payload_status_string((ShimmyPayloadStatus)i) != '\0', "every status has a message");
    }

    free(bad);
    shimmy_payload_free(packed);
    free(data);
}

int main(int argc, char **argv)
{
    bool soak = argc == 3;
    size_t bytes = soak ? (size_t)strtoul(argv[1], NULL, 10) : 16384;
    int rounds = soak ? (int)strtol(argv[2], NULL, 10) : 300;
    check(bytes >= 16384 && rounds >= 300, "usage: test_shimmy_payload [<16384 bytes or more> <300 streams or more>]");
    check(shimmy_crc32(0, (const uint8_t *)"123456789", 9) == 0xCBF43926u, "CRC-32 check value");
    test_round_trips(bytes);
    test_raw_inflate();
    test_refusals(soak ? 60000 : 8000, rounds);
    printf("shimmy_payload tests passed (%d checks).\n", g_checks);
    return 0;
}
