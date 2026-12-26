/* SPDX-License-Identifier: MIT */
/* The text a test builds must be whole, or the test would go on to check the wrong thing. */
#ifndef SHIMMY_MUST_FORMAT_H
#define SHIMMY_MUST_FORMAT_H

#include "shimmy_format.h"

#include <stdlib.h>

/** Writes the whole text into out and stops the test when it does not fit. */
SHIMMY_PRINTF(3, 4)
static inline void must_format(char *out, size_t cap, const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    int length = vsnprintf(out, cap, fmt, args);
    va_end(args);
    if (length < 0 || (size_t)length >= cap) {
        (void)fputs("must_format: the text does not fit\n", stderr);
        abort();
    }
}

/** Closes a stream and stops the test when its last bytes did not reach the file. */
static inline void must_close(FILE *file)
{
    if (fclose(file) != 0) {
        (void)fputs("must_close: the stream did not close\n", stderr);
        abort();
    }
}

#endif
