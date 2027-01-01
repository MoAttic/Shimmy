/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_CRASH_INTERNAL_H
#define SHIMMY_CRASH_INTERNAL_H

#include "shimmy/crash.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** The values the capture path knows at the moment of the crash. */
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
    uint64_t stack_pointer;
    bool has_program_counter;
    bool has_stack_pointer;

    ShimmyCrashRegister registers[SHIMMY_CRASH_MAX_REGISTERS];
    size_t register_count;
    ShimmyCrashResolvedAddr stack_words[SHIMMY_CRASH_MAX_STACK_WORDS];
    size_t stack_word_count;
    ShimmyCrashResolvedAddr backtrace[SHIMMY_CRASH_MAX_BACKTRACE];
    size_t backtrace_count;
    ShimmyCrashModule modules[SHIMMY_CRASH_MAX_MODULES];
    size_t module_count;
} ShimmyCrashCapture;

/** What the record header says about the process, known at install. */
typedef struct {
    const ShimmyGameDescriptor *desc;
    const char *build_commit;
    const char *platform;
    const char *os;
    const char *arch;
    const char *executable;
    uint64_t pid;
    uint64_t module_base;
} ShimmyCrashHeader;

/** Names the processor the program was built for. A 32 bit program on a 64 bit system is x86, whatever the machine. */
static inline const char *shimmy_crash_build_arch(void)
{
#if defined(__x86_64__) || defined(_M_X64)
    return "x86_64";
#elif defined(__i386__) || defined(_M_IX86)
    return "x86";
#elif defined(__aarch64__) || defined(_M_ARM64)
    return "aarch64";
#else
    return "unknown";
#endif
}

/** Builds the static part of a record (format, game, build_commit, platform, executable, pid) at install. */
size_t shimmy_crash_build_header(const ShimmyCrashHeader *info, char *out, size_t cap);

/** Composes the full record from the prebuilt header and one capture into buf.
 * Async-signal-safe: no allocation, no locale, no stdio, no library call. Answers the length,
 * or 0 when buf cannot hold the mandatory core fields. Diagnostic lines truncate gracefully
 * while preserving a valid end=1 marker. */
size_t shimmy_crash_compose_record(char *buf, size_t cap, const char *header, size_t header_len, const ShimmyCrashCapture *c);

/** The longest module path the map parser holds. */
#define SHIMMY_MAPS_PATH_MAX 256

/** Streaming async-signal-safe helper used by POSIX /proc/self/maps reader. */
typedef struct {
    char cur_path[SHIMMY_MAPS_PATH_MAX];
    size_t cur_path_len;
    uint64_t cur_base;
    uint64_t cur_end;
    bool cur_has_exec;
    bool cur_active;
} ShimmyProcMapsParser;

/** Where the parser puts the modules it finds. */
typedef struct {
    ShimmyCrashModule *out;
    size_t max;
    size_t *count;
} ShimmyModuleList;

/** Empties the parser. */
void shimmy_crash_proc_maps_init(ShimmyProcMapsParser *p);
/** Takes one line of the map. */
void shimmy_crash_proc_maps_feed_line(ShimmyProcMapsParser *p,
                                      const char *line,
                                      size_t len,
                                      const ShimmyModuleList *list);
/** Adds the last module once every line was fed. */
void shimmy_crash_proc_maps_finish(ShimmyProcMapsParser *p, const ShimmyModuleList *list);
#endif
