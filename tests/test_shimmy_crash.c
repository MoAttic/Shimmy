/* SPDX-License-Identifier: MIT */
/* Crash record composition, parsing, report formatting, issue links, bundle collection, the
 * explicit headless flag and, on Linux, real crashes captured by the installed signal handler
 * with both the next start handoff and the pre-spawned helper. */
#if !defined(_WIN32)
#define _GNU_SOURCE
#endif

#include "shimmy/crash.h"
#include "shimmy/desktop.h"
#include "shimmy_crash_internal.h"
#include "shimmy_fs.h"

#include <inttypes.h>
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
        fprintf(stderr, "FAIL: %s\n", what);
    }
}

static const ShimmyGameDescriptor k_desc = {
    .id = "example-game",
    .title = "Example Game",
    .version = "1.2.0",
    .accent_rgb = 0x2563EBu,
    .issue_url = "https://example.org/owner/example-game/issues/new",
};

static void join(char *out, size_t cap, const char *a, const char *b)
{
    if (!shimmy_fs_join(out, cap, a, b)) {
        fprintf(stderr, "join overflow\n");
        exit(2);
    }
}

/* ---- record ---- */

static void test_compose_and_parse(void)
{
    char header[2048];
    size_t hlen = shimmy_crash_build_header(&k_desc, "linux", "Linux 6.8\nevil=1", "x86_64", "/opt/game/example-game",
                                            4242, 0x5555000000ULL, header, sizeof header);
    check(hlen > 0, "header builds");
    check(strstr(header, "os=Linux 6.8 evil=1\n") != NULL, "a line break in a header value becomes a space");

    ShimmyCrashCapture c;
    memset(&c, 0, sizeof c);
    c.time_unix = 1797429717;
    c.thread_id = 4243;
    c.signal = 6;
    c.signal_name = "SIGABRT";
    c.signal_code = -6;
    c.fault_address = 0;
    c.program_counter = 0x5555000123ULL;
    c.has_program_counter = true;
    char rec[4096];
    size_t n = shimmy_crash_compose_record(rec, sizeof rec, header, hlen, &c);
    check(n > hlen, "record composes");
    check(strstr(rec, "signal_code=-6\n") != NULL, "negative signal code is written");
    check(strstr(rec, "program_counter=0x0000005555000123\n") != NULL, "program counter is hex");
    check(strstr(rec, "end=1\n") != NULL, "record ends with the end marker");

    ShimmyCrashRecord r;
    check(shimmy_crash_parse_record(rec, &r), "record parses");
    check(strcmp(r.title, "Example Game") == 0 && strcmp(r.version, "1.2.0") == 0, "title and version parse");
    check(strcmp(r.game_id, "example-game") == 0 && strcmp(r.platform, "linux") == 0, "id and platform parse");
    check(r.pid == 4242 && r.thread_id == 4243, "pid and thread parse");
    check(r.time_unix == 1797429717, "time parses");
    check(r.signal == 6 && r.signal_code == -6 && strcmp(r.signal_name, "SIGABRT") == 0, "signal parses");
    check(r.has_program_counter && r.program_counter == 0x5555000123ULL, "program counter parses");
    check(r.has_module_base && r.module_base == 0x5555000000ULL, "module base parses");
    check(strcmp(r.executable, "/opt/game/example-game") == 0, "executable parses");

    char tiny[32];
    check(shimmy_crash_compose_record(tiny, sizeof tiny, header, hlen, &c) == 0, "a small buffer composes nothing");

    ShimmyCrashCapture w;
    memset(&w, 0, sizeof w);
    w.seh_code = 0xC0000005u;
    w.seh_name = "EXCEPTION_ACCESS_VIOLATION";
    w.fault_address = 0x10;
    n = shimmy_crash_compose_record(rec, sizeof rec, header, hlen, &w);
    check(n > 0 && shimmy_crash_parse_record(rec, &r), "Windows record roundtrips");
    check(r.seh_code == 0xC0000005u && r.signal == 0, "exception code parses");

    check(!shimmy_crash_parse_record("format=other\nsignal=11\n", &r), "a foreign format is refused");
    check(!shimmy_crash_parse_record("", &r), "empty text is refused");
    check(shimmy_crash_parse_record("format=shimmy-crash-1\r\nsignal=11\r\nfuture_key=1\n", &r) && r.signal == 11,
          "CRLF lines and unknown keys parse");
}

static void test_names(void)
{
    check(strcmp(shimmy_crash_signal_name(11), "SIGSEGV") == 0, "SIGSEGV name");
    check(strcmp(shimmy_crash_signal_name(6), "SIGABRT") == 0, "SIGABRT name");
    check(strcmp(shimmy_crash_signal_name(999), "UNKNOWN") == 0, "unknown signal");
    check(strcmp(shimmy_crash_exception_name(0xC0000005u), "EXCEPTION_ACCESS_VIOLATION") == 0, "access violation");
    check(strcmp(shimmy_crash_exception_name(0xC00000FDu), "EXCEPTION_STACK_OVERFLOW") == 0, "stack overflow");
    check(strcmp(shimmy_crash_exception_name(1), "UNKNOWN") == 0, "unknown exception");
    ShimmyCrashRecord r;
    memset(&r, 0, sizeof r);
    r.pid = 42;
    char name[64];
    check(shimmy_crash_bundle_name(&r, name, sizeof name) && strcmp(name, "19700101-000000-42") == 0,
          "bundle name is UTC stamp and pid");
}

/* ---- report ---- */

static void sample_record(ShimmyCrashRecord *r)
{
    memset(r, 0, sizeof r[0]);
    snprintf(r->format, sizeof r->format, "%s", SHIMMY_CRASH_RECORD_FORMAT);
    snprintf(r->platform, sizeof r->platform, "linux");
    snprintf(r->os, sizeof r->os, "Linux 6.8.0");
    snprintf(r->arch, sizeof r->arch, "x86_64");
    snprintf(r->executable, sizeof r->executable, "/opt/game/example-game");
    snprintf(r->shimmy_version, sizeof r->shimmy_version, "0.1.0-unstable.1");
    r->pid = 1234;
    r->time_unix = 86400;
    r->signal = 11;
    snprintf(r->signal_name, sizeof r->signal_name, "SIGSEGV");
    r->signal_code = 1;
    r->fault_address = 0;
    r->program_counter = 0x401234;
    r->has_program_counter = true;
    r->module_base = 0x400000;
    r->has_module_base = true;
}

static void test_format(void)
{
    ShimmyCrashRecord r;
    sample_record(&r);
    char out[8192];
    size_t n = shimmy_crash_format_report(&r, &k_desc, "line one\nline two", out, sizeof out);
    check(n > 0, "report formats");
    check(strncmp(out, "Example Game crash report\n", 26) == 0, "report names the game from the descriptor");
    check(strstr(out, "Game: Example Game 1.2.0 (example-game)\n") != NULL, "game line");
    check(strstr(out, "Platform: linux, Linux 6.8.0, x86_64\n") != NULL, "platform line");
    check(strstr(out, "Time: 1970-01-02 00:00:00 UTC\n") != NULL, "UTC time line");
    check(strstr(out, "Signal: SIGSEGV (11), code 1\n") != NULL, "signal line");
    check(strstr(out, "Crash reporter") == NULL, "the report has no reporter line");
    check(strstr(out, "0.1.0-unstable.1") == NULL, "the report never shows the internal library version");
    check(strstr(out, "Shimmy") == NULL && strstr(out, "shimmy") == NULL, "the report never names the library");
    check(strstr(out, "Program counter offset: 0x1234\n") != NULL, "offset from the module base");
    check(strstr(out, "Log tail:\nline one\nline two\n") != NULL, "log tail ends with a newline");

    ShimmyCrashRecord w;
    memset(&w, 0, sizeof w);
    w.seh_code = 0xC00000FDu;
    n = shimmy_crash_format_report(&w, &k_desc, NULL, out, sizeof out);
    check(n > 0 && strstr(out, "Exception: EXCEPTION_STACK_OVERFLOW (0xC00000FD)\n") != NULL, "exception line");
    check(strstr(out, "Log tail") == NULL, "no log section without a log");

    char tiny[40];
    check(shimmy_crash_format_report(&r, &k_desc, NULL, tiny, sizeof tiny) == 0, "a small buffer formats nothing");
}

static void test_issue_link(void)
{
    ShimmyCrashRecord r;
    sample_record(&r);
    char title[256];
    shimmy_crash_issue_title(&r, &k_desc, title, sizeof title);
    check(strcmp(title, "Crash: SIGSEGV in Example Game 1.2.0") == 0, "issue title");

    char link[8192];
    check(shimmy_crash_issue_link(&k_desc, &r, "A b&c\n", 1800, link, sizeof link), "issue link builds");
    check(strcmp(link, "https://example.org/owner/example-game/issues/new"
                       "?title=Crash%3A%20SIGSEGV%20in%20Example%20Game%201.2.0&body=A%20b%26c%0A") == 0,
          "issue link is percent encoded");

    ShimmyGameDescriptor q = k_desc;
    q.issue_url = "https://example.org/new?labels=crash";
    check(shimmy_crash_issue_link(&q, &r, NULL, 1800, link, sizeof link), "issue link with a query builds");
    check(strncmp(link, "https://example.org/new?labels=crash&title=", 43) == 0, "an existing query joins with &");

    char longreport[4000];
    memset(longreport, 0, sizeof longreport);
    for (int i = 0; i < 100; ++i)
        strcat(longreport, "0123456789abcdefghijklmnopqrstu\n");
    check(shimmy_crash_issue_link(&k_desc, &r, longreport, 100, link, sizeof link), "long body builds");
    check(strstr(link, "0123456789abcdefghijklmnopqrstu%0A0123456789abcdefghijklmnopqrstu%0A0123456789abcdefghijklmnopqrstu%0A%0A") != NULL,
          "long body is cut on a line end");
    check(strstr(link, "full%20report") != NULL, "a cut body points at the full report");

    ShimmyGameDescriptor none = k_desc;
    none.issue_url = NULL;
    check(!shimmy_crash_issue_link(&none, &r, "x", 100, link, sizeof link), "no issue_url builds no link");
    char small[40];
    check(!shimmy_crash_issue_link(&k_desc, &r, "x", 100, small, sizeof small), "a small link buffer is refused");
}

/* ---- bundles ---- */

static void write_text(const char *path, const char *text)
{
    if (!shimmy_fs_write(path, text, strlen(text), NULL, 0)) {
        fprintf(stderr, "cannot write %s\n", path);
        exit(2);
    }
}

typedef struct {
    int dirs;
    int pending;
    int unreadable;
} DirCount;

static bool count_entry(const char *name, bool is_dir, void *userdata)
{
    DirCount *c = (DirCount *)userdata;
    if (is_dir)
        c->dirs++;
    else if (strstr(name, ".unreadable"))
        c->unreadable++;
    else if (strncmp(name, SHIMMY_CRASH_PENDING_PREFIX, strlen(SHIMMY_CRASH_PENDING_PREFIX)) == 0)
        c->pending++;
    return true;
}

static DirCount count_dir(const char *dir)
{
    DirCount c = {0, 0, 0};
    shimmy_fs_list(dir, count_entry, &c);
    return c;
}

static void test_collect(const char *scratch)
{
    char crash_dir[1024];
    char log_path[1024];
    char p[1024];
    join(crash_dir, sizeof crash_dir, scratch, "collect");
    shimmy_fs_remove_tree(crash_dir, NULL, 0);
    check(shimmy_desktop_mkdir_p(crash_dir, NULL, 0), "collect folder created");
    join(log_path, sizeof log_path, scratch, "game.log");
    write_text(log_path, "boot\nload level 3\nlast line before the crash\n");

    join(p, sizeof p, crash_dir, "pending-100.crash");
    write_text(p, "format=shimmy-crash-1\ntitle=Example Game\nversion=1.2.0\npid=100\ntime_unix=1000\nsignal=11\n"
                  "signal_name=SIGSEGV\nend=1\n");
    join(p, sizeof p, crash_dir, "pending-200.crash");
    write_text(p, "format=shimmy-crash-1\ntitle=Example Game\nversion=1.2.0\npid=200\ntime_unix=2000\nsignal=6\n"
                  "signal_name=SIGABRT\nend=1\n");
    join(p, sizeof p, crash_dir, "pending-300.crash");
    write_text(p, "not a record\n");
    join(p, sizeof p, crash_dir, "notes.txt");
    write_text(p, "unrelated\n");

    ShimmyCrashConfig cfg = {&k_desc, crash_dir, log_path, SHIMMY_CRASH_PRESENT_NEXT_START, true};
    ShimmyCrashBundle newest;
    char err[256];
    err[0] = '\0';
    int n = shimmy_crash_collect_pending(&cfg, &newest, err, sizeof err);
    check(n == 2, "two readable records are bundled");
    check(newest.record.pid == 200 && newest.record.signal == 6, "newest record is the later crash");
    check(strstr(newest.dir, "19700101-003320-200") != NULL, "bundle folder is named by stamp and pid");

    char report[8192];
    check(shimmy_fs_read_text(newest.report_path, report, sizeof report) > 0, "report.txt exists");
    check(strstr(report, "Signal: SIGABRT (6)") != NULL, "report.txt holds the signal");
    check(strstr(report, "last line before the crash") != NULL, "report.txt holds the log tail");
    join(p, sizeof p, newest.dir, SHIMMY_CRASH_RAW_FILE);
    check(shimmy_fs_exists(p), "crash.txt moved into the bundle");
    join(p, sizeof p, newest.dir, SHIMMY_CRASH_LOG_FILE);
    check(shimmy_fs_exists(p), "log-tail.txt is in the bundle");

    DirCount c = count_dir(crash_dir);
    check(c.dirs == 2, "two bundle folders");
    check(c.pending == 0, "no pending record is left");
    check(c.unreadable == 1, "the torn record is set aside");
    join(p, sizeof p, crash_dir, "notes.txt");
    check(shimmy_fs_exists(p), "unrelated files stay");

    check(shimmy_crash_collect_pending(&cfg, &newest, err, sizeof err) == 0, "a second collect finds nothing");

    /* The same stamp and pid never overwrite an existing bundle. */
    join(p, sizeof p, crash_dir, "pending-200.crash");
    write_text(p, "format=shimmy-crash-1\npid=200\ntime_unix=2000\nsignal=6\nend=1\n");
    check(shimmy_crash_collect_pending(&cfg, &newest, err, sizeof err) == 1, "a repeated record bundles");
    check(strstr(newest.dir, "19700101-003320-200-2") != NULL, "a repeated bundle gets a suffix");

    /* Headless is explicit: the check answers the count and opens no window. */
    join(p, sizeof p, crash_dir, "pending-400.crash");
    write_text(p, "format=shimmy-crash-1\npid=400\ntime_unix=4000\nsignal=11\nend=1\n");
    check(shimmy_crash_check_pending(&cfg) == 1, "headless check reports one crash");
    check(shimmy_crash_check_pending(&cfg) == 0, "headless check then finds none");

    ShimmyCrashConfig missing = {&k_desc, NULL, NULL, SHIMMY_CRASH_PRESENT_NEXT_START, true};
    check(shimmy_crash_collect_pending(&missing, &newest, err, sizeof err) == 0, "no crash folder collects nothing");
    join(p, sizeof p, scratch, "never-created");
    ShimmyCrashConfig absent = {&k_desc, p, NULL, SHIMMY_CRASH_PRESENT_NEXT_START, true};
    check(shimmy_crash_collect_pending(&absent, &newest, err, sizeof err) == 0, "an absent folder collects nothing");
}

static void test_install_guards(const char *scratch)
{
    char err[256];
    ShimmyCrashConfig bad = {NULL, NULL, NULL, SHIMMY_CRASH_PRESENT_NEXT_START, true};
    check(!shimmy_crash_install(&bad, err, sizeof err), "install refuses a missing descriptor");
    check(shimmy_crash_pending_path()[0] == '\0', "no pending path before install");
    char *argv_game[] = {(char *)"game", NULL};
    check(shimmy_crash_helper_main(1, argv_game, NULL) == -1, "a normal start is not the helper");
    char *argv_other[] = {(char *)"game", (char *)"--other", (char *)"3", (char *)"1", NULL};
    check(shimmy_crash_helper_main(4, argv_other, NULL) == -1, "another flag is not the helper");
    (void)scratch;
}

#if defined(_WIN32)

/* The child is this test binary started with --crash-child. It installs the capture and faults. */
static int run_crash_child(const char *crash_dir)
{
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    ShimmyCrashConfig cfg = {&k_desc, crash_dir, NULL, SHIMMY_CRASH_PRESENT_NEXT_START, true};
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
    snprintf(cmd, sizeof cmd, "\"%s\" --crash-child \"%s\"", self, crash_dir);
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

    ShimmyCrashConfig cfg = {&k_desc, crash_dir, NULL, SHIMMY_CRASH_PRESENT_NEXT_START, true};
    ShimmyCrashBundle b;
    char err[256];
    check(shimmy_crash_collect_pending(&cfg, &b, err, sizeof err) == 1, "the exception filter left one record");
    check(b.record.seh_code == 0xC0000005u, "the record names the access violation");
    check(b.record.pid == (uint64_t)pi.dwProcessId, "the record names the crashed pid");
    check(b.record.has_program_counter && b.record.has_module_base && b.record.module_base != 0,
          "the record carries the program counter and module base");
    check(strcmp(b.record.platform, "windows") == 0, "the record says windows");
}

#else

static const char *g_scratch;

static void child_quiet(void)
{
    struct rlimit no_core = {0, 0};
    setrlimit(RLIMIT_CORE, &no_core);
}

static void prev_abort_handler(int sig)
{
    (void)sig;
    _exit(42);
}

/* Forks a child that installs the capture and crashes in the named way. */
static pid_t crash_child(const char *crash_dir, const char *how, ShimmyCrashPresent present)
{
    pid_t pid = fork();
    if (pid != 0)
        return pid;
    child_quiet();
    if (strcmp(how, "chain") == 0)
        signal(SIGABRT, prev_abort_handler);
    ShimmyCrashConfig cfg = {&k_desc, crash_dir, NULL, present, true};
    char err[256];
    if (!shimmy_crash_install(&cfg, err, sizeof err))
        _exit(90);
    if (!shimmy_crash_install(&cfg, err, sizeof err) && strstr(err, "already") == NULL)
        _exit(91);
    if (strcmp(how, "segv") == 0) {
        volatile int *volatile nowhere = NULL;
        *nowhere = 7;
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
    ShimmyCrashConfig cfg = {&k_desc, crash_dir, NULL, SHIMMY_CRASH_PRESENT_NEXT_START, true};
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
#if defined(__x86_64__) || defined(__aarch64__)
    check(b.record.has_program_counter && b.record.program_counter != 0, "the program counter is captured");
#endif
    check(b.record.has_module_base, "the executable base is captured");
    check(strcmp(b.record.title, "Example Game") == 0 && strcmp(b.record.version, "1.2.0") == 0,
          "the record carries the descriptor");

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
    ShimmyCrashConfig helper_cfg = {&k_desc, helper_dir, NULL, SHIMMY_CRASH_PRESENT_NEXT_START, true};
    int helper_rc = shimmy_crash_helper_main(argc, argv, helper_dir ? &helper_cfg : NULL);
    if (helper_rc >= 0)
        return helper_rc;
#else
    if (argc >= 3 && strcmp(argv[1], "--crash-child") == 0)
        return run_crash_child(argv[2]);
#endif
    if (argc < 2) {
        fprintf(stderr, "usage: test_shimmy_crash <scratch folder>\n");
        return 2;
    }
    const char *scratch = argv[1];
    if (!shimmy_desktop_mkdir_p(scratch, NULL, 0)) {
        fprintf(stderr, "cannot create %s\n", scratch);
        return 2;
    }
    test_compose_and_parse();
    test_names();
    test_format();
    test_issue_link();
    test_collect(scratch);
    test_install_guards(scratch);
#if defined(_WIN32)
    test_real_crash_windows(scratch);
#else
    g_scratch = scratch;
    test_real_crashes(scratch);
    char helper_dir_value[1024];
    join(helper_dir_value, sizeof helper_dir_value, scratch, "helper");
    setenv("SHIMMY_TEST_CRASH_HELPER_DIR", helper_dir_value, 1);
    test_helper(scratch);
    (void)g_scratch;
#endif
    printf("test_shimmy_crash: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
