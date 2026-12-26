/* SPDX-License-Identifier: MIT */
/* Bounded text formatting that never drops the answer of vsnprintf on the floor. A path, a command or
 * a name takes shimmy_format and refuses text that does not fit. Text for a person to read takes
 * shimmy_format_clip, which cuts it at the end of the buffer on purpose. */
#ifndef SHIMMY_FORMAT_H
#define SHIMMY_FORMAT_H

#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>

#if defined(__clang__)
#define SHIMMY_PRINTF(fmt_arg, first_arg) __attribute__((format(printf, fmt_arg, first_arg)))
#elif defined(__GNUC__)
#define SHIMMY_PRINTF(fmt_arg, first_arg) __attribute__((format(gnu_printf, fmt_arg, first_arg)))
#else
#define SHIMMY_PRINTF(fmt_arg, first_arg)
#endif

/* GCC would copy these into their callers and then report each cut the check below already handles. */
#if defined(__GNUC__) && !defined(__clang__)
#define SHIMMY_SEAM [[maybe_unused]] __attribute__((noipa))
#else
#define SHIMMY_SEAM [[maybe_unused]]
#endif

/** Answers the length of the whole text, as snprintf does, for a caller that builds on it. */
[[nodiscard]] SHIMMY_SEAM SHIMMY_PRINTF(3, 4)
static int shimmy_format_len(char *out, size_t cap, const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    int length = vsnprintf(out, cap, fmt, args);
    va_end(args);
    return length;
}

/** Writes the whole text into out. False, with out empty, when it does not fit or cannot format. */
[[nodiscard]] SHIMMY_SEAM SHIMMY_PRINTF(3, 4)
static bool shimmy_format(char *out, size_t cap, const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    int length = vsnprintf(out, cap, fmt, args);
    va_end(args);
    bool whole = length >= 0 && (size_t)length < cap;
    if (!whole && cap > 0) {
        out[0] = '\0';
    }
    return whole;
}

/** Writes as much of a readable text as out holds; out is empty when the text cannot format. */
SHIMMY_SEAM SHIMMY_PRINTF(3, 4)
static void shimmy_format_clip(char *out, size_t cap, const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    int length = vsnprintf(out, cap, fmt, args);
    va_end(args);
    if (length < 0 && cap > 0) {
        out[0] = '\0';
    }
}

#endif
