/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_CRASH_H
#define SHIMMY_CRASH_H

/* Shared crash reporter.
 *
 * Capture. shimmy_crash_install prepares everything a crash needs while the process is healthy:
 * the pending record path, a preformatted header and an alternate signal stack. The crash path
 * itself only writes one small record file and then lets the crash continue.
 *  - POSIX: the signal handler calls only async-signal-safe functions (open, write, close,
 *    clock_gettime, sigaction, raise). It never forks, execs, allocates, locks or shows UI.
 *    It restores the previous handler and re-raises, so cores and debuggers still work.
 *    A Clang bounds trap raises SIGTRAP on ARM64 and SIGILL on x86, and both are captured.
 *    An attached debugger gets each signal before the handler does.
 *  - Windows: the unhandled exception filter writes the record with CreateFileW and WriteFile
 *    and never shows a dialog or waits. abort() is captured through a SIGABRT handler.
 *
 * Present. The report dialog shows in a healthy process, either:
 *  - SHIMMY_CRASH_PRESENT_NEXT_START: the next game start calls shimmy_crash_check_pending, or
 *  - SHIMMY_CRASH_PRESENT_HELPER: install pre-spawns a helper copy of the game binary. The helper
 *    blocks until the game process ends (pipe end of file on POSIX, process handle on Windows),
 *    with no timer, then shows any pending record. The game routes the helper through
 *    shimmy_crash_helper_main at the top of main().
 *
 * Headless. The headless flag in ShimmyCrashConfig is the only switch that suppresses the dialog.
 * Shimmy never guesses it from DISPLAY, WAYLAND_DISPLAY or any other variable. A headless run
 * still writes the bundle and prints its folder to stderr.
 *
 * Bundle. Each crash becomes <crash_dir>/<UTC stamp>-<pid>/ holding report.txt (the readable
 * report the dialog shows and copies), crash.txt (the raw record) and log-tail.txt when a log
 * path was configured.
 *
 * History. Dismissing the dialog keeps the bundle. Each collect keeps at most
 * max_retained_bundles bundles, and as many set aside <UTC stamp>-pending-<pid>.crash.unreadable
 * files, and removes the oldest ones past that. It touches no other name. */

#include "shimmy/shimmy.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SHIMMY_CRASH_RECORD_FORMAT "shimmy-crash-1"
#define SHIMMY_CRASH_HELPER_FLAG "--shimmy-crash-helper"
#define SHIMMY_CRASH_PENDING_PREFIX "pending-"
#define SHIMMY_CRASH_PENDING_SUFFIX ".crash"
#define SHIMMY_CRASH_REPORT_FILE "report.txt"
#define SHIMMY_CRASH_RAW_FILE "crash.txt"
#define SHIMMY_CRASH_LOG_FILE "log-tail.txt"
#define SHIMMY_CRASH_FIELD_MAX 256
#define SHIMMY_CRASH_PATH_MAX 1024
#define SHIMMY_CRASH_REPORT_MAX 65536
#define SHIMMY_CRASH_LOG_TAIL_MAX 32768
#define SHIMMY_CRASH_MAX_REGISTERS 40
#define SHIMMY_CRASH_MAX_STACK_WORDS 16
#define SHIMMY_CRASH_MAX_BACKTRACE 32
#define SHIMMY_CRASH_MAX_MODULES 64
#define SHIMMY_CRASH_REG_NAME_MAX 16
#define SHIMMY_CRASH_MODULE_NAME_MAX 128
#define SHIMMY_CRASH_SHORT_MAX 32 /* Format, platform, architecture, version and signal names. */
#define SHIMMY_CRASH_SEH_NAME_MAX 64
#define SHIMMY_CRASH_MAX_RETAINED_DEFAULT 20

/** When the report dialog shows for a crash. */
typedef enum {
    SHIMMY_CRASH_PRESENT_NEXT_START = 0,
    SHIMMY_CRASH_PRESENT_HELPER = 1
} ShimmyCrashPresent;

/** One named CPU register and its value. */
typedef struct {
    char name[SHIMMY_CRASH_REG_NAME_MAX];
    uint64_t value;
} ShimmyCrashRegister;

/** One loaded module and where it sits in memory. */
typedef struct {
    char name[SHIMMY_CRASH_MODULE_NAME_MAX]; /* Basename of executable or shared library. */
    uint64_t base;
    uint64_t size;
} ShimmyCrashModule;

/** An address resolved against the loaded modules. */
typedef struct {
    uint64_t address;
    char module_name[SHIMMY_CRASH_MODULE_NAME_MAX]; /* Empty when outside known modules. */
    uint64_t module_offset;                         /* address - module.base when resolved. */
    bool resolved;
} ShimmyCrashResolvedAddr;

/** How crash capture and presentation are set up. */
typedef struct {
    const ShimmyGameDescriptor *desc; /* title, version, accent_rgb and issue_url brand the dialog. */
    const char *crash_dir;            /* Writable folder, usually ShimmyPaths.crash_dir. Created on install. */
    const char *log_path;             /* Optional game log. Its tail is copied into each bundle. */
    ShimmyCrashPresent present;
    bool headless;                    /* True suppresses every dialog. Never inferred. */
    const char *build_commit;         /* Optional build commit or version string recorded in crash reports. */
    size_t max_retained_bundles;      /* History cap. 0 is SHIMMY_CRASH_MAX_RETAINED_DEFAULT. */
} ShimmyCrashConfig;

/** One crash, as written by the capture path and read back on the next start. */
typedef struct {
    char format[SHIMMY_CRASH_SHORT_MAX];
    char game_id[SHIMMY_CRASH_FIELD_MAX];
    char title[SHIMMY_CRASH_FIELD_MAX];
    char version[SHIMMY_CRASH_FIELD_MAX];
    char build_commit[SHIMMY_CRASH_FIELD_MAX];
    char platform[SHIMMY_CRASH_SHORT_MAX];
    char os[SHIMMY_CRASH_FIELD_MAX];
    char arch[SHIMMY_CRASH_SHORT_MAX];
    char executable[SHIMMY_CRASH_PATH_MAX];
    char shimmy_version[SHIMMY_CRASH_SHORT_MAX];
    uint64_t pid;
    uint64_t thread_id;
    int64_t time_unix;
    int signal;              /* POSIX signal number, 0 on a Windows exception. */
    char signal_name[SHIMMY_CRASH_SHORT_MAX];    /* "SIGSEGV", "SIGABRT" ... */
    int signal_code;         /* siginfo si_code. */
    uint32_t seh_code; /* Windows structured exception code, 0 on POSIX. */
    char seh_name[SHIMMY_CRASH_SEH_NAME_MAX];
    uint64_t fault_address;
    uint64_t program_counter;
    uint64_t stack_pointer;
    uint64_t module_base;    /* Load address of the game executable, 0 when unknown. */
    bool has_program_counter;
    bool has_stack_pointer;
    bool has_module_base;

    ShimmyCrashRegister registers[SHIMMY_CRASH_MAX_REGISTERS];
    size_t register_count;
    ShimmyCrashResolvedAddr stack_words[SHIMMY_CRASH_MAX_STACK_WORDS];
    size_t stack_word_count;
    ShimmyCrashResolvedAddr backtrace[SHIMMY_CRASH_MAX_BACKTRACE];
    size_t backtrace_count;
    ShimmyCrashModule modules[SHIMMY_CRASH_MAX_MODULES];
    size_t module_count;
} ShimmyCrashRecord;

/** The folder of one crash and its parsed record. */
typedef struct {
    char dir[SHIMMY_CRASH_PATH_MAX];         /* Bundle folder. */
    char report_path[SHIMMY_CRASH_PATH_MAX]; /* report.txt inside dir. */
    ShimmyCrashRecord record;
} ShimmyCrashBundle;

/* ---- Capture ---- */

/** Installs the crash capture for this process and, with PRESENT_HELPER, spawns the helper.
 * Call once, early in main, after the descriptor and crash folder are known. */
bool shimmy_crash_install(const ShimmyCrashConfig *cfg, char *err, size_t err_cap);

/** Restores the previous handlers. The helper, if any, sees the game end and exits quietly. */
void shimmy_crash_uninstall(void);

/** Answers the pending record path the capture path writes for this process. Empty before install. */
const char *shimmy_crash_pending_path(void);

/* ---- Present ---- */

/** Moves every pending record in cfg->crash_dir into a bundle. Writes the newest into *newest
 * and answers how many were found. Shows no UI. */
int shimmy_crash_collect_pending(const ShimmyCrashConfig *cfg, ShimmyCrashBundle *newest, char *err, size_t err_cap);

/** Collects pending records and shows the report dialog for the newest, unless cfg->headless.
 * Answers the number of crashes found. Call at the top of main with PRESENT_NEXT_START. */
int shimmy_crash_check_pending(const ShimmyCrashConfig *cfg);

/** When argv names the helper flag, runs the helper and answers its exit code. Otherwise answers
 * -1 at once and the game continues its normal start. cfg->present is ignored inside the helper. */
int shimmy_crash_helper_main(int argc, char **argv, const ShimmyCrashConfig *cfg);

/* Shows the report dialog for one bundle: Copy Report, Open Folder, Report Issue and Close.
 * Answers 0 when shown, 1 when no display could open (the cause is printed to stderr). */
int shimmy_crash_show_report(const ShimmyGameDescriptor *desc, const ShimmyCrashBundle *bundle);

/* ---- Report text (pure, used by every platform and by the tests) ---- */

/** Parses a raw record (key=value lines). Unknown keys are ignored. False when the format line is
 * missing or wrong. */
bool shimmy_crash_parse_record(const char *text, ShimmyCrashRecord *out);

/** Writes the readable report for a record. The descriptor fills title and version when the record
 * lacks them. log_tail may be NULL. Answers the length written, or 0 when out is too small. */
size_t shimmy_crash_format_report(const ShimmyCrashRecord *rec,
                                  const ShimmyGameDescriptor *desc,
                                  const char *log_tail,
                                  char *out,
                                  size_t out_cap);

/** Writes the one line issue title, e.g. "Crash: SIGSEGV in Example Game 1.2.0". */
size_t shimmy_crash_issue_title(const ShimmyCrashRecord *rec, const ShimmyGameDescriptor *desc, char *out, size_t out_cap);

/** Writes issue_url with title and body query parameters, percent encoded. The body is the report
 * cut at body_limit bytes on a line end. False when the descriptor has no issue_url. */
bool shimmy_crash_issue_link(const ShimmyGameDescriptor *desc,
                             const ShimmyCrashRecord *rec,
                             const char *report,
                             size_t body_limit,
                             char *out,
                             size_t out_cap);

/** Names a POSIX signal ("SIGSEGV") or a Windows exception code ("EXCEPTION_ACCESS_VIOLATION").
 * Unknown values answer "UNKNOWN". */
const char *shimmy_crash_signal_name(int sig);
/** Names a Windows exception code the same way. */
const char *shimmy_crash_exception_name(uint32_t code);

/** Writes the bundle folder name for a record: <YYYYMMDD-HHMMSS>-<pid>. */
bool shimmy_crash_bundle_name(const ShimmyCrashRecord *rec, char *out, size_t out_cap);

/* ---- Crash time diagnostic helpers (pure or on-demand, zero normal runtime overhead) ---- */

/** Resolves an address against a loaded module table into module+0xRVA.
 * Async-signal-safe: touches only its arguments. Returns true when resolved to a module. */
bool shimmy_crash_resolve_address(uint64_t address,
                                  const ShimmyCrashModule *modules,
                                  size_t module_count,
                                  ShimmyCrashResolvedAddr *out);

/** Formats a resolved address as "0x0000... (module+0xRVA)" or "0x0000..." when unresolved.
 * Returns the length written, or 0 when out is too small. */
size_t shimmy_crash_format_address(const ShimmyCrashResolvedAddr *addr, char *out, size_t out_cap);

/** Formats a CPU register snapshot into aligned lines. Returns the length written, or 0 on overflow. */
size_t shimmy_crash_format_registers(const ShimmyCrashRegister *regs,
                                     size_t reg_count,
                                     char *out,
                                     size_t out_cap);

/** Parses Linux/Android /proc/self/maps text into executable loaded modules (base and size).
 * Async-signal-safe: uses only stack storage. Returns the number of modules written. */
size_t shimmy_crash_parse_proc_maps(const char *maps_text, ShimmyCrashModule *out, size_t max_modules);

/** Captures the current thread's native stack backtrace addresses without crashing.
 * Returns the number of frames written into out_addrs. */
size_t shimmy_crash_capture_backtrace(uint64_t *out_addrs, size_t max_frames);

/** Collects the current process's loaded executable and shared library modules on demand.
 * Returns the number of modules written into out_modules. */
size_t shimmy_crash_collect_modules(ShimmyCrashModule *out_modules, size_t max_modules);

#endif
