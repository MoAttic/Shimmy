/* SPDX-License-Identifier: MIT */
/* Crash record composition, parsing, report formatting, issue links, bundle collection and the
 * explicit headless flag. test_shimmy_crash_posix.c covers the POSIX capture. */
#include "shimmy/crash.h"
#include "shimmy/desktop.h"
#include "memfs.h"
#include "shimmy_crash_internal.h"
#include "shimmy_fs.h"
#include "must_format.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char s_arg_game[] = "game";
static char s_arg_other[] = "--other";
static char s_arg_3[] = "3";
static char s_arg_1[] = "1";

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
    .accent_rgb = 0x2563EBu,
    .issue_url = "https://example.org/owner/example-game/issues/new",
};

static void join(char *out, size_t cap, const char *a, const char *b)
{
    if (!shimmy_fs_join(out, cap, a, b)) {
        (void)fprintf(stderr, "join overflow\n");
        exit(2);
    }
}

/* ---- record ---- */

static void test_compose_and_parse(void)
{
    char header[2048];
    ShimmyCrashHeader info = {&k_desc, "commit-deadbeef", "linux", "Linux 6.8\nevil=1", "x86_64",
                              "/games/example/example-game", 4242, 0x5555000000ULL};
    size_t hlen = shimmy_crash_build_header(&info, header, sizeof header);
    check(hlen > 0, "header builds");
    check(strstr(header, "os=Linux 6.8 evil=1\n") != NULL, "a line break in a header value becomes a space");
    check(strstr(header, "build_commit=commit-deadbeef\n") != NULL, "build commit is written to header");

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
    check(strcmp(r.build_commit, "commit-deadbeef") == 0, "build commit parses");
    check(strcmp(r.game_id, "example-game") == 0 && strcmp(r.platform, "linux") == 0, "id and platform parse");
    check(r.pid == 4242 && r.thread_id == 4243, "pid and thread parse");
    check(r.time_unix == 1797429717, "time parses");
    check(r.signal == 6 && r.signal_code == -6 && strcmp(r.signal_name, "SIGABRT") == 0, "signal parses");
    check(r.has_program_counter && r.program_counter == 0x5555000123ULL, "program counter parses");
    check(r.has_module_base && r.module_base == 0x5555000000ULL, "module base parses");
    check(strcmp(r.executable, "/games/example/example-game") == 0, "executable parses");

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
    check(strcmp(shimmy_crash_signal_name(5), "SIGTRAP") == 0, "SIGTRAP name");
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
    must_format(r->format, sizeof r->format, "%s", SHIMMY_CRASH_RECORD_FORMAT);
    must_format(r->platform, sizeof r->platform, "linux");
    must_format(r->os, sizeof r->os, "Linux 6.8.0");
    must_format(r->arch, sizeof r->arch, "x86_64");
    must_format(r->executable, sizeof r->executable, "/games/example/example-game");
    must_format(r->shimmy_version, sizeof r->shimmy_version, "0.1.0-unstable.1");
    r->pid = 1234;
    r->time_unix = 86400;
    r->signal = 11;
    must_format(r->signal_name, sizeof r->signal_name, "SIGSEGV");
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

    static const char line[] = "0123456789abcdefghijklmnopqrstu\n";
    char longreport[4000];
    for (size_t i = 0; i < 100; ++i) {
        memcpy(longreport + i * (sizeof line - 1), line, sizeof line);
    }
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

/* ---- crash time diagnostic unit tests (registers, stack RVA, backtrace, modules) ---- */

static void test_diagnostics_helpers(void)
{
    /* 1. Module RVA resolution and address formatting. */
    ShimmyCrashModule mods[3];
    memset(mods, 0, sizeof mods);
    must_format(mods[0].name, sizeof mods[0].name, "game.exe");
    mods[0].base = 0x00007ff700000000ULL;
    mods[0].size = 0x00200000ULL;
    must_format(mods[1].name, sizeof mods[1].name, "kernel32.dll");
    mods[1].base = 0x00007ff810000000ULL;
    mods[1].size = 0x000c0000ULL;
    must_format(mods[2].name, sizeof mods[2].name, "zero.dll");
    mods[2].base = 0x00007ff900000000ULL;
    mods[2].size = 0;

    ShimmyCrashResolvedAddr ra;
    check(shimmy_crash_resolve_address(0x00007ff70001a2b0ULL, mods, 3, &ra), "interior address resolves");
    check(ra.resolved && strcmp(ra.module_name, "game.exe") == 0 && ra.module_offset == 0x1a2b0ULL,
          "resolved module name and RVA match");

    char abuf[128];
    check(shimmy_crash_format_address(&ra, abuf, sizeof abuf) > 0 &&
              strcmp(abuf, "0x00007ff70001a2b0 (game.exe+0x1a2b0)") == 0,
          "formatted resolved address shows module+0xRVA");

    check(shimmy_crash_resolve_address(0x00007ff700000000ULL, mods, 3, &ra) && ra.module_offset == 0,
          "exact module base resolves to +0x0");
    check(shimmy_crash_resolve_address(0x00007ff7001fffffULL, mods, 3, &ra) && ra.module_offset == 0x1fffffULL,
          "last byte in module resolves");
    check(!shimmy_crash_resolve_address(0x00007ff700200000ULL, mods, 3, &ra) && !ra.resolved,
          "exclusive module end does not resolve");
    check(!shimmy_crash_resolve_address(0, mods, 3, &ra) && !ra.resolved, "NULL address never resolves");
    check(shimmy_crash_format_address(&ra, abuf, sizeof abuf) > 0 && strcmp(abuf, "0x0000000000000000") == 0,
          "unresolved NULL address formats cleanly");
    check(!shimmy_crash_resolve_address(0x00007ff900000000ULL, mods, 3, &ra), "zero size module is ignored");

    /* 2. Register snapshot formatting (x86_64 and ARM64). */
    ShimmyCrashRegister x64_regs[6] = {
        {"RIP", 0x0ULL},
        {"RSP", 0x000000a00010f800ULL},
        {"RBP", 0x000000a00010f840ULL},
        {"RAX", 0x0ULL},
        {"RBX", 0x1234ULL},
        {"R15", 0xdeadbeefULL},
    };
    char reg_out[512];
    size_t rn = shimmy_crash_format_registers(x64_regs, 6, reg_out, sizeof reg_out);
    check(rn > 0, "x64 registers format");
    check(strstr(reg_out, "RIP   =0x0000000000000000") != NULL &&
              strstr(reg_out, "RSP   =0x000000a00010f800") != NULL &&
              strstr(reg_out, "R15   =0x00000000deadbeef") != NULL,
          "x64 register text carries RIP, RSP, and R15");
    char reg_tiny[16];
    check(shimmy_crash_format_registers(x64_regs, 6, reg_tiny, sizeof reg_tiny) == 0,
          "tiny register buffer fails cleanly");

    /* 3. /proc/self/maps parser (Linux & Android). */
    static const char k_maps[] =
        "55a1b2000000-55a1b2002000 r--p 00000000 08:01 1001 /games/example/brindlebox\n"
        "55a1b2002000-55a1b2040000 r-xp 00002000 08:01 1001 /games/example/brindlebox\n"
        "55a1b2040000-55a1b2050000 rw-p 00040000 08:01 1001 /games/example/brindlebox\n"
        "7f0000000000-7f0000100000 r--p 00000000 08:01 2002 /games/example/assets.pak\n"
        "7f1000000000-7f1000028000 r--p 00000000 08:01 3003 /usr/lib/x86_64-linux-gnu/libc.so.6\n"
        "7f1000028000-7f10001b0000 r-xp 00028000 08:01 3003 /usr/lib/x86_64-linux-gnu/libc.so.6\n"
        "7f10001b0000-7f1000200000 rw-p 001b0000 08:01 3003 /usr/lib/x86_64-linux-gnu/libc.so.6\n"
        "7fff12340000-7fff12361000 rw-p 00000000 00:00 0    [stack]\n"
        "7fff123fe000-7fff12400000 r-xp 00000000 00:00 0    [vdso]\n";
    ShimmyCrashModule parsed_mods[8];
    size_t mc = shimmy_crash_parse_proc_maps(k_maps, parsed_mods, 8);
    check(mc == 3, "maps parser extracts executable, libc, and vdso while skipping data files and stack");
    check(strcmp(parsed_mods[0].name, "brindlebox") == 0 && parsed_mods[0].base == 0x55a1b2000000ULL &&
              parsed_mods[0].size == 0x50000ULL,
          "maps parser merges contiguous ELF segments from offset 0");
    check(strcmp(parsed_mods[1].name, "libc.so.6") == 0 && parsed_mods[1].base == 0x7f1000000000ULL &&
              parsed_mods[1].size == 0x200000ULL,
          "maps parser extracts shared library basename, base, and size");
    check(strcmp(parsed_mods[2].name, "[vdso]") == 0 && parsed_mods[2].size == 0x2000ULL,
          "maps parser keeps [vdso]");

    /* 4. Simulated Windows x64 NULL function pointer call (call rax where rax=0) roundtrip & report. */
    char header[2048];
    ShimmyCrashHeader info = {&k_desc, "a1b2c3d", "windows", "Windows 10.0.19045", "x86_64",
                              "C:\\Games\\Example\\game.exe", 7777, 0x00007ff700000000ULL};
    size_t hlen = shimmy_crash_build_header(&info, header, sizeof header);
    check(hlen > 0, "simulated windows header builds");

    ShimmyCrashCapture cap;
    memset(&cap, 0, sizeof cap);
    cap.time_unix = 1797429900;
    cap.thread_id = 8888;
    cap.seh_code = 0xC0000005u;
    cap.seh_name = "EXCEPTION_ACCESS_VIOLATION";
    cap.fault_address = 0;
    cap.program_counter = 0;
    cap.has_program_counter = true;
    cap.stack_pointer = 0x000000a00010f800ULL;
    cap.has_stack_pointer = true;
    cap.module_count = 2;
    cap.modules[0] = mods[0];
    cap.modules[1] = mods[1];
    cap.register_count = 6;
    for (size_t i = 0; i < 6; ++i) {
        cap.registers[i] = x64_regs[i];
    }
    /* Top stack word [SP+0x00] holds the exact caller RVA after call rax (rax=0). */
    shimmy_crash_resolve_address(0x00007ff70001a2b0ULL, cap.modules, cap.module_count, &cap.stack_words[0]);
    shimmy_crash_resolve_address(0x0000000000000042ULL, cap.modules, cap.module_count, &cap.stack_words[1]);
    cap.stack_word_count = 2;
    shimmy_crash_resolve_address(0x0ULL, cap.modules, cap.module_count, &cap.backtrace[0]);
    shimmy_crash_resolve_address(0x00007ff70001a2b0ULL, cap.modules, cap.module_count, &cap.backtrace[1]);
    shimmy_crash_resolve_address(0x00007ff810012000ULL, cap.modules, cap.module_count, &cap.backtrace[2]);
    cap.backtrace_count = 3;

    char raw[16384];
    size_t n = shimmy_crash_compose_record(raw, sizeof raw, header, hlen, &cap);
    check(n > 0 && strstr(raw, "end=1\n") != NULL, "simulated NULL-PC crash record composes");

    ShimmyCrashRecord rec;
    check(shimmy_crash_parse_record(raw, &rec), "simulated NULL-PC crash record parses");
    check(strcmp(rec.build_commit, "a1b2c3d") == 0, "simulated build_commit roundtrips");
    check(rec.has_stack_pointer && rec.stack_pointer == 0x000000a00010f800ULL, "stack pointer roundtrips");
    check(rec.register_count == 6 && strcmp(rec.registers[0].name, "RIP") == 0 && rec.registers[0].value == 0,
          "registers roundtrip");
    check(rec.stack_word_count == 2 && rec.stack_words[0].resolved &&
              strcmp(rec.stack_words[0].module_name, "game.exe") == 0 && rec.stack_words[0].module_offset == 0x1a2b0ULL,
          "stack[0] caller RVA roundtrips");
    check(rec.backtrace_count == 3 && rec.backtrace[1].resolved &&
              strcmp(rec.backtrace[2].module_name, "kernel32.dll") == 0,
          "backtrace frames roundtrip with module+RVA");
    check(rec.module_count == 2 && strcmp(rec.modules[0].name, "game.exe") == 0 &&
              rec.modules[0].size == 0x00200000ULL,
          "loaded module table roundtrips");

    char report[16384];
    size_t rlen = shimmy_crash_format_report(&rec, &k_desc, NULL, report, sizeof report);
    check(rlen > 0, "simulated NULL-PC report formats");
    check(strstr(report, "Build commit: a1b2c3d\n") != NULL, "report shows build commit");
    check(strstr(report, "\nRegisters:\n") != NULL && strstr(report, "RIP   =0x0000000000000000") != NULL,
          "report shows full register snapshot");
    check(strstr(report, "\nStack words (from SP):\n") != NULL &&
              strstr(report, "[SP+0x00] 0x00007ff70001a2b0 (game.exe+0x1a2b0)") != NULL,
          "report shows top stack word resolved as module+0xRVA");
    check(strstr(report, "\nBacktrace:\n") != NULL &&
              strstr(report, "#01 0x00007ff70001a2b0 (game.exe+0x1a2b0)") != NULL,
          "report shows backtrace with module+0xRVA");
    check(strstr(report, "\nLoaded modules:\n") != NULL && strstr(report, "game.exe") != NULL &&
              strstr(report, "kernel32.dll") != NULL,
          "report shows loaded module table");
}

/* ---- bundles ---- */

static void write_text(const char *path, const char *text)
{
    if (!shimmy_fs_write(path, text, strlen(text), NULL, 0)) {
        (void)fprintf(stderr, "cannot write %s\n", path);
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
    if (is_dir) {
        c->dirs++;
    } else if (strstr(name, ".unreadable")) {
        c->unreadable++;
    } else if (strncmp(name, SHIMMY_CRASH_PENDING_PREFIX, strlen(SHIMMY_CRASH_PENDING_PREFIX)) == 0) {
        c->pending++;
    }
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

    ShimmyCrashConfig cfg = {&k_desc, crash_dir, log_path, SHIMMY_CRASH_PRESENT_NEXT_START, true, NULL, 0};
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

    ShimmyCrashConfig missing = {&k_desc, NULL, NULL, SHIMMY_CRASH_PRESENT_NEXT_START, true, NULL, 0};
    check(shimmy_crash_collect_pending(&missing, &newest, err, sizeof err) == 0, "no crash folder collects nothing");
    join(p, sizeof p, scratch, "never-created");
    ShimmyCrashConfig absent = {&k_desc, p, NULL, SHIMMY_CRASH_PRESENT_NEXT_START, true, NULL, 0};
    check(shimmy_crash_collect_pending(&absent, &newest, err, sizeof err) == 0, "an absent folder collects nothing");
}

/* ---- history cap ---- */

static void put(const char *crash_dir, const char *name, const char *text)
{
    char p[1024];
    join(p, sizeof p, crash_dir, name);
    write_text(p, text);
}

static void make_bundle(const char *crash_dir, const char *name)
{
    char dir[1024];
    join(dir, sizeof dir, crash_dir, name);
    check(shimmy_desktop_mkdir_p(dir, NULL, 0), "old bundle folder created");
    put(dir, SHIMMY_CRASH_REPORT_FILE, "old report\n");
}

static bool has(const char *crash_dir, const char *name)
{
    char p[1024];
    join(p, sizeof p, crash_dir, name);
    return shimmy_fs_exists(p);
}

static void test_history_cap(const char *scratch)
{
    char crash_dir[1024];
    char name[64];
    char err[256];
    ShimmyCrashBundle newest;
    join(crash_dir, sizeof crash_dir, scratch, "history");
    check(shimmy_desktop_mkdir_p(crash_dir, NULL, 0), "history folder created");
    ShimmyCrashConfig cfg = {&k_desc, crash_dir, NULL, SHIMMY_CRASH_PRESENT_NEXT_START, true, NULL, 0};

    /* Accumulates up to the default cap. */
    for (int i = 0; i < SHIMMY_CRASH_MAX_RETAINED_DEFAULT; ++i) {
        must_format(name, sizeof name, "20260101-0000%02d-7", i);
        make_bundle(crash_dir, name);
        must_format(name, sizeof name, "20260101-0000%02d-pending-7.crash.unreadable", i);
        put(crash_dir, name, "torn\n");
    }
    make_bundle(crash_dir, "screens");
    make_bundle(crash_dir, "20200101-000000-backup");
    put(crash_dir, "notes.unreadable", "mine\n");
    put(crash_dir, "20200101-000000-1", "a file with a bundle name\n");
    err[0] = '\0';
    check(shimmy_crash_collect_pending(&cfg, &newest, err, sizeof err) == 0 && !err[0], "a full history collects");
    DirCount c = count_dir(crash_dir);
    check(c.dirs == SHIMMY_CRASH_MAX_RETAINED_DEFAULT + 2, "no bundle is removed at the cap");
    check(c.unreadable == SHIMMY_CRASH_MAX_RETAINED_DEFAULT + 1, "no set aside file is removed at the cap");

    /* One past the cap removes the oldest of each kind. A file without a stamp is the oldest. */
    put(crash_dir, "pending-9.crash.unreadable", "torn before stamps\n");
    put(crash_dir, "pending-8.crash", "format=shimmy-crash-1\npid=8\ntime_unix=1798761600\nsignal=11\nend=1\n");
    put(crash_dir, "pending-6.crash", "torn\n");
    check(shimmy_crash_collect_pending(&cfg, &newest, err, sizeof err) == 1 && !err[0], "one past the cap collects");
    c = count_dir(crash_dir);
    check(c.dirs == SHIMMY_CRASH_MAX_RETAINED_DEFAULT + 2, "bundles stay at the cap");
    check(c.unreadable == SHIMMY_CRASH_MAX_RETAINED_DEFAULT + 1, "set aside files stay at the cap");
    check(!has(crash_dir, "20260101-000000-7") && has(crash_dir, "20260101-000001-7"), "the oldest bundle goes");
    check(shimmy_fs_exists(newest.report_path), "the new bundle stays");
    check(!has(crash_dir, "pending-9.crash.unreadable"), "the file without a stamp goes first");
    check(!has(crash_dir, "20260101-000000-pending-7.crash.unreadable") &&
              has(crash_dir, "20260101-000001-pending-7.crash.unreadable"),
          "the oldest stamped file goes next");
    check(has(crash_dir, "screens") && has(crash_dir, "20200101-000000-backup"), "other folders stay");
    check(has(crash_dir, "notes.unreadable") && has(crash_dir, "20200101-000000-1"), "other files stay");

    /* A small cap keeps the bundle just collected even when its clock is behind. */
    cfg.max_retained_bundles = 1;
    put(crash_dir, "pending-5.crash", "format=shimmy-crash-1\npid=5\ntime_unix=1000\nsignal=11\nend=1\n");
    put(crash_dir, "pending-4.crash.tmp", "half written\n");
    check(shimmy_crash_collect_pending(&cfg, &newest, err, sizeof err) == 1, "a record from a slow clock collects");
    check(shimmy_fs_exists(newest.report_path), "the bundle just collected stays");
    check(count_dir(crash_dir).dirs == 3, "only the collected bundle is left beside other folders");
    check(has(crash_dir, "pending-4.crash.tmp"), "an unfinished record stays");
}

static void test_install_guards(void)
{
    char err[256];
    ShimmyCrashConfig bad = {NULL, NULL, NULL, SHIMMY_CRASH_PRESENT_NEXT_START, true, NULL, 0};
    check(!shimmy_crash_install(&bad, err, sizeof err), "install refuses a missing descriptor");
    check(shimmy_crash_pending_path()[0] == '\0', "no pending path before install");
    char *argv_game[] = {s_arg_game, NULL};
    check(shimmy_crash_helper_main(1, argv_game, NULL) == -1, "a normal start is not the helper");
    char *argv_other[] = {s_arg_game, s_arg_other, s_arg_3, s_arg_1, NULL};
    check(shimmy_crash_helper_main(4, argv_other, NULL) == -1, "another flag is not the helper");
}

static void test_build_arch(void)
{
#if defined(__x86_64__) || defined(__i386__)
    check(strcmp(shimmy_crash_build_arch(), sizeof(void *) == 4 ? "x86" : "x86_64") == 0,
          "a record names the processor of the build");
#endif
}

int main(void)
{
    memfs_start();
    test_compose_and_parse();
    test_names();
    test_format();
    test_issue_link();
    test_diagnostics_helpers();
    test_collect(MEMFS_ROOT);
    test_history_cap(MEMFS_ROOT);
    test_install_guards();
    test_build_arch();
    memfs_stop();
    printf("test_shimmy_crash: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
