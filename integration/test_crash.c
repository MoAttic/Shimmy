/* SPDX-License-Identifier: MIT */
/* Real crashes of a child process, captured by the installed handler, with the next start handoff and
 * on Linux the pre-spawned helper. */
#include "shimmy/crash.h"
#include "shimmy/desktop.h"
#include "shimmy_crash_internal.h"
#include "shimmy_fs.h"
#include "must_format.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <signal.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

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

static const ShimmyGameDescriptor k_desc = {
    .id = "example-game",
    .title = "Example Game",
    .version = "1.2.0",
};

static void join(char *out, size_t cap, const char *a, const char *b)
{
    if (!shimmy_fs_join(out, cap, a, b)) {
        (void)fprintf(stderr, "join overflow\n");
        exit(2);
    }
}

/* Loaded modules and a backtrace of this process, which does not crash. */
static void test_live_capture(void)
{
    ShimmyCrashModule mods[SHIMMY_CRASH_MAX_MODULES];
    size_t count = shimmy_crash_collect_modules(mods, SHIMMY_CRASH_MAX_MODULES);
    check(count > 0, "live module collection finds loaded modules");

    uint64_t frames[SHIMMY_CRASH_MAX_BACKTRACE];
    size_t depth = shimmy_crash_capture_backtrace(frames, SHIMMY_CRASH_MAX_BACKTRACE);
    check(depth >= 1, "live backtrace captures frames without crashing");

    bool any_resolved = false;
    for (size_t i = 0; i < depth; ++i) {
        ShimmyCrashResolvedAddr f;
        if (shimmy_crash_resolve_address(frames[i], mods, count, &f)) {
            any_resolved = true;
        }
    }
    check(any_resolved, "at least one live backtrace frame resolves against live module table");
}

#if defined(_WIN32)

/* The child is this test binary started with --crash-child. It installs the capture and faults. */
static int run_crash_child(const char *crash_dir)
{
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    ShimmyCrashConfig cfg = {&k_desc, crash_dir, NULL, SHIMMY_CRASH_PRESENT_NEXT_START, true, "win-test-commit"};
    char err[256];
    if (!shimmy_crash_install(&cfg, err, sizeof err))
        return 90;
    volatile int *volatile nowhere = NULL;
    *nowhere = 7;
    return 92;
}

static void test_real_crash_windows(const char *scratch)
{
    char crash_dir[1024];
    join(crash_dir, sizeof crash_dir, scratch, "real");
    shimmy_fs_remove_tree(crash_dir, NULL, 0);
    char self[MAX_PATH];
    if (!GetModuleFileNameA(NULL, self, MAX_PATH)) {
        check(0, "the test reads its own path");
        return;
    }
    char cmd[3 * MAX_PATH];
    must_format(cmd, sizeof cmd, "\"%s\" --crash-child \"%s\"", self, crash_dir);
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof si);
    memset(&pi, 0, sizeof pi);
    si.cb = sizeof si;
    if (!CreateProcessA(self, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
        check(0, "the crash child starts");
        return;
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    check(code == 0xC0000005u, "the fault ends the child with EXCEPTION_ACCESS_VIOLATION");

    ShimmyCrashConfig cfg = {&k_desc, crash_dir, NULL, SHIMMY_CRASH_PRESENT_NEXT_START, true, "win-test-commit"};
    ShimmyCrashBundle b;
    char err[256];
    check(shimmy_crash_collect_pending(&cfg, &b, err, sizeof err) == 1, "the exception filter left one record");
    check(b.record.seh_code == 0xC0000005u, "the record names the access violation");
    check(b.record.pid == (uint64_t)pi.dwProcessId, "the record names the crashed pid");
    check(b.record.has_program_counter && b.record.has_module_base && b.record.module_base != 0,
          "the record carries the program counter and module base");
    check(strcmp(b.record.build_commit, "win-test-commit") == 0, "the record carries build_commit");
    check(b.record.register_count >= 10, "the record carries CPU registers");
    check(b.record.stack_word_count > 0, "the record carries top stack words");
    check(b.record.backtrace_count > 0, "the record carries a native backtrace");
    check(b.record.module_count > 0, "the record carries loaded modules");
    check(strcmp(b.record.platform, "windows") == 0, "the record says windows");
}

#else

/* The default action owns every crash signal, so a crash ends the child with that signal. Without
 * this a sanitizer runtime owns them, and the capture hands the signal back to it. */
static void child_quiet(void)
{
    static const int signals[] = {SIGSEGV, SIGABRT, SIGBUS, SIGILL, SIGFPE};
    struct rlimit no_core = {0, 0};
    setrlimit(RLIMIT_CORE, &no_core);
    for (size_t i = 0; i < sizeof signals / sizeof signals[0]; ++i) {
        if (signal(signals[i], SIG_DFL) == SIG_ERR) {
            _exit(89);
        }
    }
}

static void prev_abort_handler(int sig)
{
    (void)sig;
    _exit(42);
}

/* A sanitizer checks a pointer before the access and ends the process itself, so the two functions
 * that fault on purpose are built without one. */
#define FAULTS __attribute__((noinline, no_sanitize("address"), no_sanitize("undefined")))

FAULTS static void trigger_null_store(void)
{
    volatile int *volatile nowhere = NULL;
    *nowhere = 7; /* NOLINT(clang-analyzer-core.NullDereference) */
}

FAULTS static void trigger_null_fn_call(void)
{
    void (*volatile null_fn)(void) = NULL;
    null_fn(); /* NOLINT(clang-analyzer-core.CallAndMessage) */
    /* Prevent tail-call optimization so [SP+0x00] / LR always holds our return address. */
    volatile int after = 1;
    (void)after;
    _exit(93);
}

/* Forks a child that installs the capture and crashes in the named way. */
static pid_t crash_child(const char *crash_dir, const char *how, ShimmyCrashPresent present)
{
    pid_t pid = fork();
    if (pid != 0) {
        return pid;
    }
    child_quiet();
    if (strcmp(how, "chain") == 0) {
        if (signal(SIGABRT, prev_abort_handler) == SIG_ERR) {
            _exit(89);
        }
    }
    ShimmyCrashConfig cfg = {&k_desc, crash_dir, NULL, present, true, "posix-test-commit"};
    char err[256];
    if (!shimmy_crash_install(&cfg, err, sizeof err)) {
        _exit(90);
    }
    if (!shimmy_crash_install(&cfg, err, sizeof err) && strstr(err, "already") == NULL) {
        _exit(91);
    }
    if (strcmp(how, "segv") == 0) {
        trigger_null_store();
    } else if (strcmp(how, "nullcall") == 0) {
        trigger_null_fn_call();
    } else if (strcmp(how, "abort") == 0 || strcmp(how, "chain") == 0) {
        abort();
    } else if (strcmp(how, "clean") == 0) {
        shimmy_crash_uninstall();
        _exit(0);
    }
    _exit(92);
}

static void test_real_crashes(const char *scratch)
{
    char crash_dir[1024];
    join(crash_dir, sizeof crash_dir, scratch, "real");
    shimmy_fs_remove_tree(crash_dir, NULL, 0);
    ShimmyCrashConfig cfg = {&k_desc, crash_dir, NULL, SHIMMY_CRASH_PRESENT_NEXT_START, true, "posix-test-commit"};
    ShimmyCrashBundle b;
    char err[256];
    int status = 0;

    pid_t pid = crash_child(crash_dir, "segv", SHIMMY_CRASH_PRESENT_NEXT_START);
    waitpid(pid, &status, 0);
    check(WIFSIGNALED(status) && WTERMSIG(status) == SIGSEGV, "a fault still ends the process with SIGSEGV");
    check(shimmy_crash_collect_pending(&cfg, &b, err, sizeof err) == 1, "the fault left one record");
    check(b.record.pid == (uint64_t)pid, "the record names the crashed pid");
    check(b.record.signal == SIGSEGV && b.record.signal_code > 0, "the record names SIGSEGV from a fault");
    check(b.record.fault_address == 0, "the fault address is NULL");
    check(strcmp(b.record.build_commit, "posix-test-commit") == 0, "the record carries build_commit");
#if defined(__x86_64__) || defined(__aarch64__)
    check(b.record.has_program_counter && b.record.program_counter != 0, "the program counter is captured");
    check(b.record.has_stack_pointer && b.record.stack_pointer != 0, "the stack pointer is captured");
    check(b.record.register_count >= 16, "full CPU register snapshot is captured");
#endif
    check(b.record.module_count > 0, "loaded modules are captured on crash");
    check(b.record.stack_word_count > 0, "top stack words are captured on crash");
    check(b.record.backtrace_count > 0, "native backtrace is captured on crash");
    check(b.record.has_module_base, "the executable base is captured");
    check(strcmp(b.record.title, "Example Game") == 0 && strcmp(b.record.version, "1.2.0") == 0,
          "the record carries the descriptor");
    char segv_report[32768];
    check(shimmy_fs_read_text(b.report_path, segv_report, sizeof segv_report) > 0, "segv report.txt is readable");
    check(strstr(segv_report, "Build commit: posix-test-commit\n") != NULL &&
              strstr(segv_report, "\nRegisters:\n") != NULL &&
              strstr(segv_report, "\nStack words (from SP):\n") != NULL &&
              strstr(segv_report, "\nBacktrace:\n") != NULL &&
              strstr(segv_report, "\nLoaded modules:\n") != NULL,
          "segv report.txt includes build commit, registers, stack words, backtrace, and loaded modules");

    /* Real NULL function pointer jump (PC=0x0): [SP+0x00] / backtrace must pinpoint caller RVA. */
    pid = crash_child(crash_dir, "nullcall", SHIMMY_CRASH_PRESENT_NEXT_START);
    waitpid(pid, &status, 0);
    check(WIFSIGNALED(status) && WTERMSIG(status) == SIGSEGV, "NULL call ends child with SIGSEGV");
    check(shimmy_crash_collect_pending(&cfg, &b, err, sizeof err) == 1, "NULL call left one record");
    check(b.record.has_program_counter && b.record.program_counter == 0, "NULL call captures PC=0x0");
    check(b.record.fault_address == 0, "NULL call captures fault_address=0x0");
    check(b.record.stack_word_count > 0, "NULL call captures stack words");
#if defined(__x86_64__) || defined(__i386__)
    check(b.record.stack_words[0].resolved && strstr(b.record.stack_words[0].module_name, "integration_crash") != NULL,
          "NULL call [SP+0x00] resolves to caller module+0xRVA");
#endif
    bool bt_has_caller = false;
    for (size_t i = 0; i < b.record.backtrace_count; ++i) {
        if (b.record.backtrace[i].resolved && strstr(b.record.backtrace[i].module_name, "integration_crash") != NULL) {
            bt_has_caller = true;
        }
    }
    check(bt_has_caller, "NULL call backtrace pinpoints its caller in this program");

    pid = crash_child(crash_dir, "abort", SHIMMY_CRASH_PRESENT_NEXT_START);
    waitpid(pid, &status, 0);
    check(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT, "abort still ends the process with SIGABRT");
    check(shimmy_crash_collect_pending(&cfg, &b, err, sizeof err) == 1, "abort left one record");
    check(b.record.signal == SIGABRT && b.record.signal_code <= 0, "the record names a sent SIGABRT");

    pid = crash_child(crash_dir, "chain", SHIMMY_CRASH_PRESENT_NEXT_START);
    waitpid(pid, &status, 0);
    check(WIFEXITED(status) && WEXITSTATUS(status) == 42, "the previous SIGABRT handler still runs");
    check(shimmy_crash_collect_pending(&cfg, &b, err, sizeof err) == 1, "the chained crash left one record");

    pid = crash_child(crash_dir, "clean", SHIMMY_CRASH_PRESENT_NEXT_START);
    waitpid(pid, &status, 0);
    check(WIFEXITED(status) && WEXITSTATUS(status) == 0, "a clean exit exits 0");
    check(shimmy_crash_collect_pending(&cfg, &b, err, sizeof err) == 0, "a clean exit leaves no record");
}

typedef struct {
    int dirs;
    int pending;
} DirCount;

static bool count_entry(const char *name, bool is_dir, void *userdata)
{
    DirCount *c = (DirCount *)userdata;
    if (is_dir) {
        c->dirs++;
    } else if (strncmp(name, SHIMMY_CRASH_PENDING_PREFIX, strlen(SHIMMY_CRASH_PENDING_PREFIX)) == 0) {
        c->pending++;
    }
    return true;
}

static DirCount count_dir(const char *dir)
{
    DirCount c = {0, 0};
    shimmy_fs_list(dir, count_entry, &c);
    return c;
}

/* The helper is this test binary started with the helper flag. It sees end of file on its pipe
 * when the crashed child dies, bundles the record and exits. This process becomes its subreaper,
 * so the test waits on the helper's real exit instead of a timer. */
static void test_helper(const char *scratch)
{
    char crash_dir[1024];
    join(crash_dir, sizeof crash_dir, scratch, "helper");
    shimmy_fs_remove_tree(crash_dir, NULL, 0);
    if (prctl(PR_SET_CHILD_SUBREAPER, 1) != 0) {
        check(0, "this process can become a subreaper");
        return;
    }
    int status = 0;
    pid_t pid = crash_child(crash_dir, "segv", SHIMMY_CRASH_PRESENT_HELPER);
    waitpid(pid, &status, 0);
    check(WIFSIGNALED(status) && WTERMSIG(status) == SIGSEGV, "the helper run still ends with SIGSEGV");

    int helper_status = -1;
    pid_t helper = waitpid(-1, &helper_status, 0);
    check(helper > 0 && WIFEXITED(helper_status) && WEXITSTATUS(helper_status) == 0, "the helper exits 0");

    DirCount c = count_dir(crash_dir);
    check(c.dirs == 1 && c.pending == 0, "the helper bundled the record");

    /* A clean exit wakes the helper too, and it finds nothing. */
    pid = crash_child(crash_dir, "clean", SHIMMY_CRASH_PRESENT_HELPER);
    waitpid(pid, &status, 0);
    helper = waitpid(-1, &helper_status, 0);
    check(helper > 0 && WIFEXITED(helper_status) && WEXITSTATUS(helper_status) == 0, "the helper exits after a clean exit");
    c = count_dir(crash_dir);
    check(c.dirs == 1 && c.pending == 0, "a clean exit adds no bundle");
    prctl(PR_SET_CHILD_SUBREAPER, 0);
}
#endif

int main(int argc, char **argv)
{
#if !defined(_WIN32)
    /* The helper reads its crash folder the same way the game does. The test passes it through
     * its own scratch variable. */
    const char *helper_dir = getenv("SHIMMY_TEST_CRASH_HELPER_DIR");
    ShimmyCrashConfig helper_cfg = {&k_desc, helper_dir, NULL, SHIMMY_CRASH_PRESENT_NEXT_START, true, NULL};
    int helper_rc = shimmy_crash_helper_main(argc, argv, helper_dir ? &helper_cfg : NULL);
    if (helper_rc >= 0) {
        return helper_rc;
    }
#else
    if (argc >= 3 && strcmp(argv[1], "--crash-child") == 0)
        return run_crash_child(argv[2]);
#endif
    if (argc < 2) {
        (void)fprintf(stderr, "usage: integration_crash <scratch folder>\n");
        return 2;
    }
    const char *scratch = argv[1];
    if (!shimmy_desktop_mkdir_p(scratch, NULL, 0)) {
        (void)fprintf(stderr, "cannot create %s\n", scratch);
        return 2;
    }
    test_live_capture();
#if defined(_WIN32)
    test_real_crash_windows(scratch);
#else
    test_real_crashes(scratch);
    char helper_dir_value[1024];
    join(helper_dir_value, sizeof helper_dir_value, scratch, "helper");
    setenv("SHIMMY_TEST_CRASH_HELPER_DIR", helper_dir_value, 1);
    test_helper(scratch);
#endif
    printf("integration_crash: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
