/* SPDX-License-Identifier: MIT */
/* The POSIX capture path and the helper on a fake ShimmyPosix table: signal actions, signal stack,
 * memory map, process memory, pipe and start. No process starts and no signal is raised, so the
 * handler runs as a plain function call. */
#include "shimmy/crash.h"
#include "shimmy_crash_internal.h"
#include "shimmy_fs.h"
#include "shimmy_posix.h"
#include "memfs.h"
#include "must_format.h"

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ucontext.h>
#include <unistd.h>

enum { FD_MAPS = 60, FD_MEM = 61, FD_RECORD = 62, FD_PIPE_READ = 70, FD_PIPE_WRITE = 71, FD_PIPE_MOVED = 72, SIGNALS = 65 };

static const char k_maps[] =
    "00400000-00500000 r-xp 00000000 08:01 1 /games/example/game\n"
    "7f0000000000-7f0000100000 r-xp 00000000 08:01 2 /usr/lib/libc.so.6\n";

static const int k_captured[] = {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT, SIGTRAP};
enum { CAPTURED = 6 };

static struct {
    struct sigaction actions[SIGNALS];
    int refused_signal;
    bool stack_refused;
    int stack_live;
    size_t maps_at;
    uintptr_t stack_top;
    char record[65536];
    size_t record_len;
    char record_path[SHIMMY_CRASH_PATH_MAX];
    int raised;
    int spawn_result;
    char spawn_args[4][SHIMMY_CRASH_PATH_MAX];
    int spawn_count;
    bool closed_write_end;
} k;

static int kernel_set_action(int sig, const struct sigaction *act, struct sigaction *old)
{
    if (sig == k.refused_signal) {
        errno = EINVAL;
        return -1;
    }
    if (old) {
        *old = k.actions[sig];
    }
    if (act) {
        k.actions[sig] = *act;
    }
    return 0;
}

static int kernel_set_stack(const stack_t *next, stack_t *old)
{
    if (k.stack_refused) {
        errno = ENOMEM;
        return -1;
    }
    if (old) {
        memset(old, 0, sizeof *old);
        old->ss_flags = SS_DISABLE;
    }
    if (next) {
        k.stack_live = ((unsigned)next->ss_flags & (unsigned)SS_DISABLE) ? 0 : 1;
    }
    return 0;
}

static int kernel_open_read(const char *path)
{
    if (strcmp(path, "/proc/self/maps") == 0) {
        k.maps_at = 0;
        return FD_MAPS;
    }
    return strcmp(path, "/proc/self/mem") == 0 ? FD_MEM : -1;
}

static int kernel_open_record(const char *path)
{
    must_format(k.record_path, sizeof k.record_path, "%s", path);
    k.record_len = 0;
    return FD_RECORD;
}

static ssize_t kernel_read_fd(int fd, void *out, size_t cap)
{
    if (fd != FD_MAPS) {
        return 0;
    }
    size_t left = strlen(k_maps) - k.maps_at;
    size_t n = left < cap ? left : cap;
    memcpy(out, k_maps + k.maps_at, n);
    k.maps_at += n;
    return (ssize_t)n;
}

static ssize_t kernel_read_at(int fd, ShimmyPosixRead into, uint64_t at)
{
    (void)at;
    if (fd != FD_MEM || into.cap < sizeof k.stack_top) {
        return -1;
    }
    memset(into.out, 0, into.cap);
    memcpy(into.out, &k.stack_top, sizeof k.stack_top);
    return (ssize_t)into.cap;
}

static ssize_t kernel_write_fd(int fd, const void *data, size_t len)
{
    if (fd != FD_RECORD || k.record_len + len > sizeof k.record) {
        return -1;
    }
    memcpy(k.record + k.record_len, data, len);
    k.record_len += len;
    return (ssize_t)len;
}

static void kernel_close_fd(int fd)
{
    if (fd == FD_RECORD) {
        (void)shimmy_fs_write(k.record_path, k.record, k.record_len, NULL, 0);
    }
    k.closed_write_end = k.closed_write_end || fd == FD_PIPE_WRITE;
}

static int kernel_raise_signal(int sig)
{
    k.raised = sig;
    return 0;
}

static int kernel_open_pipe(int ends[2])
{
    ends[0] = FD_PIPE_READ;
    ends[1] = FD_PIPE_WRITE;
    return 0;
}

static int kernel_close_on_exec(int fd)
{
    (void)fd;
    return 0;
}

static int kernel_lift_fd(int fd, int floor)
{
    (void)fd;
    (void)floor;
    return FD_PIPE_MOVED;
}

static int kernel_spawn(const ShimmyPosixProgram *program, pid_t *pid)
{
    k.spawn_count++;
    for (int i = 0; i < 4 && program->argv[i]; ++i) {
        must_format(k.spawn_args[i], sizeof k.spawn_args[i], "%s", program->argv[i]);
    }
    *pid = 4242;
    return k.spawn_result;
}

static void kernel_leave(int code)
{
    (void)fprintf(stderr, "FAIL: the capture left the process with %d\n", code);
    exit(1);
}

static const ShimmyPosix k_kernel = {
    .open_pipe = kernel_open_pipe,
    .close_on_exec = kernel_close_on_exec,
    .lift_fd = kernel_lift_fd,
    .read_fd = kernel_read_fd,
    .read_at = kernel_read_at,
    .write_fd = kernel_write_fd,
    .open_read = kernel_open_read,
    .open_record = kernel_open_record,
    .close_fd = kernel_close_fd,
    .leave = kernel_leave,
    .spawn = kernel_spawn,
    .set_action = kernel_set_action,
    .set_stack = kernel_set_stack,
    .raise_signal = kernel_raise_signal,
};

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

static const ShimmyGameDescriptor k_desc = {.id = "example-game", .title = "Example Game", .version = "1.2.0"};

#define CRASH_DIR MEMFS_ROOT "/crashes"

static ShimmyCrashConfig config(ShimmyCrashPresent present)
{
    ShimmyCrashConfig cfg = {&k_desc, CRASH_DIR, NULL, present, true, "posix-test-commit", 0};
    return cfg;
}

static void reset(void)
{
    shimmy_crash_uninstall();
    memset(&k, 0, sizeof k);
    k.stack_top = 0x401234;
    memfs_start();
}

static bool install(ShimmyCrashPresent present)
{
    ShimmyCrashConfig cfg = config(present);
    char err[256];
    return shimmy_crash_install(&cfg, err, sizeof err);
}

/* Runs the installed handler the way the kernel would, with the registers of a fault. A process
 * captures one crash, so each test that delivers one runs in its own run of this program. */
static void deliver(int sig, int code, uint64_t pc)
{
    siginfo_t info;
    ucontext_t context;
    memset(&info, 0, sizeof info);
    memset(&context, 0, sizeof context);
    info.si_signo = sig;
    info.si_code = code;
#if defined(__x86_64__)
    context.uc_mcontext.gregs[REG_RIP] = (greg_t)pc;
    context.uc_mcontext.gregs[REG_RSP] = (greg_t)0x7ffd0000;
#elif defined(__aarch64__)
    context.uc_mcontext.pc = pc;
    context.uc_mcontext.sp = 0x7ffd0000;
    context.uc_mcontext.regs[30] = 0x401234;
#else
    (void)pc;
#endif
    void (*handler)(int, siginfo_t *, void *) = k.actions[sig].sa_sigaction;
    check(handler != NULL, "the signal has a handler");
    if (handler) {
        handler(sig, &info, &context);
    }
}

/* Collects the way the next start does, with the capture of the crashed run gone. */
static int collect(ShimmyCrashBundle *bundle)
{
    shimmy_crash_uninstall();
    ShimmyCrashConfig cfg = config(SHIMMY_CRASH_PRESENT_NEXT_START);
    char err[256];
    return shimmy_crash_collect_pending(&cfg, bundle, err, sizeof err);
}

static void previous_abort(int sig)
{
    (void)sig;
}

static void test_fault(void)
{
    reset();
    check(install(SHIMMY_CRASH_PRESENT_NEXT_START), "the capture installs");
    deliver(SIGSEGV, SEGV_MAPERR, 0x401500);
    check(k.raised == 0, "a fault is not raised again, the instruction repeats");
    check(k.actions[SIGSEGV].sa_handler == SIG_DFL, "the fault goes back to the default action");
    ShimmyCrashBundle b;
    check(collect(&b) == 1, "the fault left one record");
    check(b.record.pid == (uint64_t)getpid(), "the record names the crashed pid");
    check(b.record.signal == SIGSEGV && b.record.signal_code > 0, "the record names SIGSEGV from a fault");
    check(b.record.fault_address == 0 && b.record.time_unix > 0, "the record holds the address and time");
    check(strcmp(b.record.build_commit, "posix-test-commit") == 0, "the record carries build_commit");
    check(strcmp(b.record.title, "Example Game") == 0 && strcmp(b.record.version, "1.2.0") == 0,
          "the record carries the descriptor");
    check(b.record.module_count == 2, "loaded modules are captured");
    check(b.record.stack_word_count > 0 && b.record.backtrace_count > 0, "stack words and backtrace are captured");
    check(b.record.has_module_base, "the executable base is captured");
#if defined(__x86_64__) || defined(__aarch64__)
    check(b.record.has_program_counter && b.record.program_counter == 0x401500, "the program counter is captured");
    check(b.record.has_stack_pointer && b.record.stack_pointer == 0x7ffd0000, "the stack pointer is captured");
    check(b.record.register_count >= 16, "the register snapshot is captured");
#endif
    char report[32768];
    check(shimmy_fs_read_text(b.report_path, report, sizeof report) > 0, "report.txt is readable");
    check(strstr(report, "Build commit: posix-test-commit\n") != NULL && strstr(report, "\nRegisters:\n") != NULL &&
              strstr(report, "\nStack words (from SP):\n") != NULL && strstr(report, "\nBacktrace:\n") != NULL &&
              strstr(report, "\nLoaded modules:\n") != NULL,
          "report.txt holds commit, registers, stack words, backtrace and modules");
}

static void test_null_call(void)
{
    reset();
    check(install(SHIMMY_CRASH_PRESENT_NEXT_START), "the capture installs");
    deliver(SIGSEGV, SEGV_MAPERR, 0);
    ShimmyCrashBundle b;
    check(collect(&b) == 1, "a NULL call left one record");
#if defined(__x86_64__) || defined(__aarch64__)
    check(b.record.has_program_counter && b.record.program_counter == 0, "a NULL call captures PC=0x0");
    check(b.record.backtrace_count >= 2 && b.record.backtrace[1].address == 0x401234 &&
              strcmp(b.record.backtrace[1].module_name, "game") == 0,
          "the backtrace pinpoints the caller of the NULL call");
#endif
    check(b.record.stack_words[0].resolved && strcmp(b.record.stack_words[0].module_name, "game") == 0,
          "the first stack word resolves into the game");
}

static void test_abort(void)
{
    reset();
    k.actions[SIGABRT].sa_handler = previous_abort;
    check(install(SHIMMY_CRASH_PRESENT_NEXT_START), "the capture installs");
    deliver(SIGABRT, SI_TKILL, 0x401500);
    check(k.raised == SIGABRT, "a sent signal is raised again");
    check(k.actions[SIGABRT].sa_handler == previous_abort, "the previous SIGABRT handler is put back");
    ShimmyCrashBundle b;
    check(collect(&b) == 1 && b.record.signal == SIGABRT && b.record.signal_code <= 0,
          "the record names a sent SIGABRT");
}

/* A bounds trap on ARM64 runs its instruction again, so the earlier action meets it there. An x86
 * breakpoint stops past itself, so it is raised again. The earlier action stands for whatever took
 * SIGTRAP before the game, such as an in-process debugging tool. */
static void test_trap(void)
{
    reset();
    k.actions[SIGTRAP].sa_handler = previous_abort;
    check(install(SHIMMY_CRASH_PRESENT_NEXT_START), "the capture installs");
    deliver(SIGTRAP, TRAP_BRKPT, 0x401500);
#if defined(__x86_64__) || defined(__i386__)
    check(k.raised == SIGTRAP, "an x86 breakpoint is raised again");
#else
    check(k.raised == 0, "the trap instruction repeats on its own");
#endif
    check(k.actions[SIGTRAP].sa_handler == previous_abort, "the previous SIGTRAP handler is put back");
    ShimmyCrashBundle b;
    check(collect(&b) == 1 && b.record.signal == SIGTRAP, "the record names SIGTRAP");
    char report[32768];
    check(shimmy_fs_read_text(b.report_path, report, sizeof report) > 0 && strstr(report, "Signal: SIGTRAP (5)") != NULL,
          "the report the dialog shows names SIGTRAP");
}

static void test_ignored_fault(void)
{
    reset();
    k.actions[SIGFPE].sa_handler = SIG_IGN;
    check(install(SHIMMY_CRASH_PRESENT_NEXT_START), "the capture installs");
    deliver(SIGFPE, FPE_INTDIV, 0x401500);
    check(k.actions[SIGFPE].sa_handler == SIG_DFL, "an ignored fault falls back to the default action");
}

static void test_install(void)
{
    reset();
    check(install(SHIMMY_CRASH_PRESENT_NEXT_START), "the capture installs");
    for (size_t i = 0; i < CAPTURED; ++i) {
        unsigned wanted = (unsigned)SA_SIGINFO | (unsigned)SA_ONSTACK;
        check(((unsigned)k.actions[k_captured[i]].sa_flags & wanted) == wanted,
              "each crash signal gets a handler on the signal stack");
    }
    check(k.stack_live == 1, "the handler has a stack of its own");
    ShimmyCrashConfig cfg = config(SHIMMY_CRASH_PRESENT_NEXT_START);
    char err[256] = {0};
    check(!shimmy_crash_install(&cfg, err, sizeof err) && strstr(err, "already") != NULL, "a second install is refused");
    shimmy_crash_uninstall();
    ShimmyCrashBundle b;
    check(collect(&b) == 0, "a clean exit leaves no record");
    check(shimmy_crash_pending_path()[0] == '\0', "no pending path after uninstall");

    reset();
    k.actions[SIGBUS].sa_handler = previous_abort;
    check(install(SHIMMY_CRASH_PRESENT_NEXT_START), "the capture installs");
    shimmy_crash_uninstall();
    check(k.actions[SIGBUS].sa_handler == previous_abort && k.actions[SIGSEGV].sa_handler == SIG_DFL,
          "every earlier action is put back");

    reset();
    k.refused_signal = SIGILL;
    check(!install(SHIMMY_CRASH_PRESENT_NEXT_START), "a refused signal fails the install");
    check(k.actions[SIGSEGV].sa_handler == SIG_DFL && k.actions[SIGBUS].sa_handler == SIG_DFL,
          "the signals taken before are handed back");

    reset();
    k.stack_refused = true;
    check(!install(SHIMMY_CRASH_PRESENT_NEXT_START), "no signal stack fails the install");
    check(k.actions[SIGSEGV].sa_handler == SIG_DFL, "and takes no signal");
}

static void test_helper_start(void)
{
    reset();
    check(install(SHIMMY_CRASH_PRESENT_HELPER), "the capture installs with a helper");
    check(k.spawn_count == 1 && strcmp(k.spawn_args[1], SHIMMY_CRASH_HELPER_FLAG) == 0,
          "the helper is this program started with the helper flag");
    char fd_text[16];
    must_format(fd_text, sizeof fd_text, "%d", FD_PIPE_MOVED + 1);
    check(strcmp(k.spawn_args[2], fd_text) == 0, "the helper is told the descriptor of its pipe");
    shimmy_crash_uninstall();
    check(k.closed_write_end, "a clean end closes the pipe, which wakes the helper");

    reset();
    k.spawn_result = ENOENT;
    check(install(SHIMMY_CRASH_PRESENT_HELPER), "capture stays on when the helper does not start");
    check(((unsigned)k.actions[SIGSEGV].sa_flags & (unsigned)SA_SIGINFO) != 0, "the handler is in place");
}

static void test_modules(void)
{
    reset();
    ShimmyCrashModule modules[SHIMMY_CRASH_MAX_MODULES];
    size_t count = shimmy_crash_collect_modules(modules, SHIMMY_CRASH_MAX_MODULES);
    check(count == 2 && strcmp(modules[0].name, "game") == 0 && modules[0].base == 0x400000,
          "the memory map lists the loaded modules");
    uint64_t frames[SHIMMY_CRASH_MAX_BACKTRACE];
    check(shimmy_crash_capture_backtrace(frames, SHIMMY_CRASH_MAX_BACKTRACE) > 0, "a live backtrace has frames");
    ShimmyCrashResolvedAddr resolved;
    check(shimmy_crash_resolve_address(0x401111, modules, count, &resolved) && resolved.module_offset == 0x1111,
          "an address resolves against the table");
}

/* The helper reads the pipe to its end and bundles the record the crashed game left. It runs last
 * in its own program, since a helper never captures again. */
static void test_helper_bundles(void)
{
    reset();
    check(install(SHIMMY_CRASH_PRESENT_HELPER), "the capture installs with a helper");
    deliver(SIGSEGV, SEGV_MAPERR, 0x401500);
    ShimmyCrashConfig cfg = config(SHIMMY_CRASH_PRESENT_NEXT_START);
    static char game[] = "game";
    static char flag[] = SHIMMY_CRASH_HELPER_FLAG;
    static char fd[] = "73";
    static char pid[] = "100";
    char *argv[] = {game, flag, fd, pid, NULL};
    char record[SHIMMY_CRASH_PATH_MAX];
    must_format(record, sizeof record, "%s", shimmy_crash_pending_path());
    check(shimmy_fs_exists(record), "the crash left its record");
    /* The helper is another process, with no capture of its own. */
    shimmy_crash_uninstall();
    check(shimmy_crash_helper_main(4, argv, &cfg) == 0, "the helper exits 0 once the pipe ends");
    check(!shimmy_fs_exists(record), "the helper bundled the record");
    check(!install(SHIMMY_CRASH_PRESENT_NEXT_START), "the helper never installs a second capture");
}

int main(int argc, char **argv)
{
    static const struct {
        const char *name;
        void (*run)(void);
    } k_tests[] = {
        {"install", test_install},         {"fault", test_fault},
        {"null-call", test_null_call},     {"abort", test_abort},
        {"ignored", test_ignored_fault},   {"helper-start", test_helper_start},
        {"modules", test_modules},         {"helper-bundles", test_helper_bundles},
        {"trap", test_trap},
    };
    const char *wanted = argc > 1 ? argv[1] : "";
    shimmy_posix_use(&k_kernel);
    for (size_t i = 0; i < sizeof k_tests / sizeof k_tests[0]; ++i) {
        if (strcmp(wanted, k_tests[i].name) == 0) {
            k_tests[i].run();
        }
    }
    check(g_checks > 0, "the named test exists");
    shimmy_crash_uninstall();
    shimmy_posix_use(NULL);
    memfs_stop();
    printf("test_shimmy_crash_posix %s: %d checks, %d failures\n", wanted, g_checks, g_failures);
    return g_failures ? 1 : 0;
}
