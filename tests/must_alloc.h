/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_TEST_MUST_ALLOC_H
#define SHIMMY_TEST_MUST_ALLOC_H

/* Memory for tests. A test that cannot get memory ends at once with the cause. */

#include <stdio.h>
#include <stdlib.h>

/** Answers len bytes that are not cleared, or ends the test. */
static inline void *must_alloc(size_t len)
{
    void *p = malloc(len);
    if (!p) {
        (void)fputs("FAIL: out of memory\n", stderr);
        exit(1);
    }
    return p;
}

/** Answers len cleared bytes, or ends the test. */
static inline void *must_zalloc(size_t len)
{
    void *p = calloc(1, len);
    if (!p) {
        (void)fputs("FAIL: out of memory\n", stderr);
        exit(1);
    }
    return p;
}

#endif
