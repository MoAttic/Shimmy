/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_NETUDP_CHECK_H
#define SHIMMY_NETUDP_CHECK_H

#include <stdint.h>
#include <stdio.h>
#include <string.h>

static int g_checks;
static int g_failures;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        g_checks++;                                                                                \
        if (!(cond)) {                                                                             \
            (void)fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);         \
            g_failures++;                                                                          \
        }                                                                                          \
    } while (0)

/** Reads one hexadecimal digit. */
static inline uint8_t hex_digit(char c) {
    return (uint8_t)(c <= '9' ? c - '0' : c - 'a' + 10);
}

/** Reads lower case hexadecimal text and returns its byte count. */
static inline size_t from_hex(const char *text, uint8_t *out) {
    size_t count = strlen(text) / 2;
    for (size_t i = 0; i < count; i++) {
        out[i] = (uint8_t)(hex_digit(text[2 * i]) << 4 | hex_digit(text[2 * i + 1]));
    }
    return count;
}

/** True when bytes equal a hexadecimal text. */
static inline bool equals_hex(const uint8_t *bytes, const char *text) {
    for (size_t i = 0; i < strlen(text) / 2; i++) {
        if (bytes[i] != (uint8_t)(hex_digit(text[2 * i]) << 4 | hex_digit(text[2 * i + 1]))) {
            return false;
        }
    }
    return true;
}

/** Prints the totals and returns the exit code. */
static inline int finish(const char *name) {
    (void)printf("%s: %d checks, %d failed\n", name, g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}

#endif
