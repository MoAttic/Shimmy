/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_CRASH_INTERNAL_H
#define SHIMMY_CRASH_INTERNAL_H

#include "shimmy/crash.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The values the capture path knows at the moment of the crash. */
typedef struct {
    int64_t time_unix;
    uint64_t thread_id;
    int signal;
    const char *signal_name; /* Static string or NULL. */
    int signal_code;
    uint32_t seh_code;    /* Windows structured exception code. The SDK reserves "exception_code". */
    const char *seh_name; /* Static string or NULL. */
    uint64_t fault_address;
    uint64_t program_counter;
    bool has_program_counter;
} ShimmyCrashCapture;

/* Builds the static part of a record (format, game, platform, executable, pid) at install. */
size_t shimmy_crash_build_header(const ShimmyGameDescriptor *desc,
                                 const char *platform,
                                 const char *os,
                                 const char *arch,
                                 const char *executable,
                                 uint64_t pid,
                                 uint64_t module_base,
                                 char *out,
                                 size_t cap);

/* Composes the full record from the prebuilt header and one capture into buf.
 * Async-signal-safe: no allocation, no locale, no stdio, no library call. Answers the length,
 * or 0 when buf is too small. */
size_t shimmy_crash_compose_record(char *buf, size_t cap, const char *header, size_t header_len, const ShimmyCrashCapture *c);

const char *shimmy_crash_library_version(void);

#endif
