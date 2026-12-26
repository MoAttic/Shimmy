/* SPDX-License-Identifier: MIT */
/* POSIX crash capture and the pre-spawned helper (Linux and Android).
 *
 * Everything that can fail or allocate happens in shimmy_crash_install while the process is
 * healthy. Normal execution has zero debug instrumentation and zero runtime overhead. Inside the
 * signal handler only, full CPU registers, top stack words, native backtrace, and loaded modules
 * are collected using async-signal-safe syscalls and fixed buffers, then written with open, write
 * and close before restoring the previous disposition. */
#if !defined(_WIN32)

#include "shimmy/crash.h"
#include "shimmy/desktop.h"
#include "shimmy/paths.h"
#include "shimmy_crash_internal.h"
#include "shimmy_fs.h"
#include "shimmy_format.h"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <link.h>
#include <signal.h>
#if !defined(__ANDROID__) || (defined(__ANDROID_API__) && __ANDROID_API__ >= 28)
#define SHIMMY_HAS_POSIX_SPAWN 1
#include <spawn.h>
#else
#define SHIMMY_HAS_POSIX_SPAWN 0
#endif
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/utsname.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>

#if defined(__ANDROID__)
#include <unwind.h>
#elif defined(__GLIBC__)
#include <execinfo.h>
#elif defined(__GNUC__) || defined(__clang__)
#include <unwind.h>
#endif

#if SHIMMY_HAS_POSIX_SPAWN

#define HELPER_FD_MIN 10
#endif
#define ALT_STACK_SIZE ((size_t)128 * 1024)

static const int k_signals[] = {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT};
#define SIGNAL_COUNT (sizeof k_signals / sizeof k_signals[0])

static struct {
    bool installed;
    bool in_helper;
    char pending_path[SHIMMY_CRASH_PATH_MAX];
    char header[4096];
    size_t header_len;
    char record[32768];
    ShimmyCrashCapture capture;
    struct sigaction old[SIGNAL_COUNT];
    void *alt_stack_mem;
    stack_t old_alt_stack;
    bool alt_stack_set;
    int helper_write_fd;
} g = {.helper_write_fd = -1};

static atomic_flag g_busy = ATOMIC_FLAG_INIT;

static void set_err(char *err, size_t cap, const char *msg)
{
    if (err && cap) {
        shimmy_format_clip(err, cap, "%s", msg);
    }
}

/* Async-signal-safe: a switch over constants answering static strings. */
static const char *signal_name_safe(int sig)
{
    switch (sig) {
    case SIGSEGV:
        return "SIGSEGV";
    case SIGBUS:
        return "SIGBUS";
    case SIGILL:
        return "SIGILL";
    case SIGFPE:
        return "SIGFPE";
    case SIGABRT:
        return "SIGABRT";
    default:
        return "UNKNOWN";
    }
}

static void add_reg_safe(ShimmyCrashCapture *c, const char *name, uint64_t value)
{
    if (c->register_count >= SHIMMY_CRASH_MAX_REGISTERS || !name) {
        return;
    }
    ShimmyCrashRegister *r = &c->registers[c->register_count++];
    size_t i = 0;
    while (i + 1 < sizeof r->name && name[i] != '\0') {
        r->name[i] = name[i];
        ++i;
    }
    r->name[i] = '\0';
    r->value = value;
}

static uint64_t capture_registers_from_ucontext(void *uctx, ShimmyCrashCapture *c)
{
    uint64_t link_reg = 0;
    if (!uctx) {
        return 0;
    }
#if defined(__linux__) && defined(__x86_64__)
    const ucontext_t *uc = (const ucontext_t *)uctx;
    const greg_t *r = uc->uc_mcontext.gregs;
    c->program_counter = (uint64_t)r[REG_RIP];
    c->has_program_counter = true;
    c->stack_pointer = (uint64_t)r[REG_RSP];
    c->has_stack_pointer = true;
    add_reg_safe(c, "RIP", (uint64_t)r[REG_RIP]);
    add_reg_safe(c, "RSP", (uint64_t)r[REG_RSP]);
    add_reg_safe(c, "RBP", (uint64_t)r[REG_RBP]);
    add_reg_safe(c, "RFLAGS", (uint64_t)r[REG_EFL]);
    add_reg_safe(c, "RAX", (uint64_t)r[REG_RAX]);
    add_reg_safe(c, "RBX", (uint64_t)r[REG_RBX]);
    add_reg_safe(c, "RCX", (uint64_t)r[REG_RCX]);
    add_reg_safe(c, "RDX", (uint64_t)r[REG_RDX]);
    add_reg_safe(c, "RSI", (uint64_t)r[REG_RSI]);
    add_reg_safe(c, "RDI", (uint64_t)r[REG_RDI]);
    add_reg_safe(c, "R8", (uint64_t)r[REG_R8]);
    add_reg_safe(c, "R9", (uint64_t)r[REG_R9]);
    add_reg_safe(c, "R10", (uint64_t)r[REG_R10]);
    add_reg_safe(c, "R11", (uint64_t)r[REG_R11]);
    add_reg_safe(c, "R12", (uint64_t)r[REG_R12]);
    add_reg_safe(c, "R13", (uint64_t)r[REG_R13]);
    add_reg_safe(c, "R14", (uint64_t)r[REG_R14]);
    add_reg_safe(c, "R15", (uint64_t)r[REG_R15]);
#elif defined(__linux__) && defined(__aarch64__)
    const ucontext_t *uc = (const ucontext_t *)uctx;
    static const char *const k_xnames[31] = {
        "X0",  "X1",  "X2",  "X3",  "X4",  "X5",  "X6",  "X7",  "X8",  "X9",  "X10",
        "X11", "X12", "X13", "X14", "X15", "X16", "X17", "X18", "X19", "X20", "X21",
        "X22", "X23", "X24", "X25", "X26", "X27", "X28", "X29", "X30"};
    c->program_counter = (uint64_t)uc->uc_mcontext.pc;
    c->has_program_counter = true;
    c->stack_pointer = (uint64_t)uc->uc_mcontext.sp;
    c->has_stack_pointer = true;
    link_reg = (uint64_t)uc->uc_mcontext.regs[30];
    add_reg_safe(c, "PC", (uint64_t)uc->uc_mcontext.pc);
    add_reg_safe(c, "LR", link_reg);
    add_reg_safe(c, "SP", (uint64_t)uc->uc_mcontext.sp);
    add_reg_safe(c, "PSTATE", (uint64_t)uc->uc_mcontext.pstate);
    for (size_t i = 0; i < 31; ++i)
        add_reg_safe(c, k_xnames[i], (uint64_t)uc->uc_mcontext.regs[i]);
#elif defined(__linux__) && defined(__i386__)
    const ucontext_t *uc = (const ucontext_t *)uctx;
    const greg_t *r = uc->uc_mcontext.gregs;
    c->program_counter = (uint64_t)(uint32_t)r[REG_EIP];
    c->has_program_counter = true;
    c->stack_pointer = (uint64_t)(uint32_t)r[REG_ESP];
    c->has_stack_pointer = true;
    add_reg_safe(c, "EIP", (uint64_t)(uint32_t)r[REG_EIP]);
    add_reg_safe(c, "ESP", (uint64_t)(uint32_t)r[REG_ESP]);
    add_reg_safe(c, "EBP", (uint64_t)(uint32_t)r[REG_EBP]);
    add_reg_safe(c, "EFLAGS", (uint64_t)(uint32_t)r[REG_EFL]);
    add_reg_safe(c, "EAX", (uint64_t)(uint32_t)r[REG_EAX]);
    add_reg_safe(c, "EBX", (uint64_t)(uint32_t)r[REG_EBX]);
    add_reg_safe(c, "ECX", (uint64_t)(uint32_t)r[REG_ECX]);
    add_reg_safe(c, "EDX", (uint64_t)(uint32_t)r[REG_EDX]);
    add_reg_safe(c, "ESI", (uint64_t)(uint32_t)r[REG_ESI]);
    add_reg_safe(c, "EDI", (uint64_t)(uint32_t)r[REG_EDI]);
#elif defined(__linux__) && defined(__arm__)
    const ucontext_t *uc = (const ucontext_t *)uctx;
    c->program_counter = (uint64_t)(uint32_t)uc->uc_mcontext.arm_pc;
    c->has_program_counter = true;
    c->stack_pointer = (uint64_t)(uint32_t)uc->uc_mcontext.arm_sp;
    c->has_stack_pointer = true;
    link_reg = (uint64_t)(uint32_t)uc->uc_mcontext.arm_lr;
    add_reg_safe(c, "PC", c->program_counter);
    add_reg_safe(c, "LR", link_reg);
    add_reg_safe(c, "SP", c->stack_pointer);
    add_reg_safe(c, "CPSR", (uint64_t)(uint32_t)uc->uc_mcontext.arm_cpsr);
    add_reg_safe(c, "R0", (uint64_t)(uint32_t)uc->uc_mcontext.arm_r0);
    add_reg_safe(c, "R1", (uint64_t)(uint32_t)uc->uc_mcontext.arm_r1);
    add_reg_safe(c, "R2", (uint64_t)(uint32_t)uc->uc_mcontext.arm_r2);
    add_reg_safe(c, "R3", (uint64_t)(uint32_t)uc->uc_mcontext.arm_r3);
    add_reg_safe(c, "R4", (uint64_t)(uint32_t)uc->uc_mcontext.arm_r4);
    add_reg_safe(c, "R5", (uint64_t)(uint32_t)uc->uc_mcontext.arm_r5);
    add_reg_safe(c, "R6", (uint64_t)(uint32_t)uc->uc_mcontext.arm_r6);
    add_reg_safe(c, "R7", (uint64_t)(uint32_t)uc->uc_mcontext.arm_r7);
    add_reg_safe(c, "R8", (uint64_t)(uint32_t)uc->uc_mcontext.arm_r8);
    add_reg_safe(c, "R9", (uint64_t)(uint32_t)uc->uc_mcontext.arm_r9);
    add_reg_safe(c, "R10", (uint64_t)(uint32_t)uc->uc_mcontext.arm_r10);
    add_reg_safe(c, "FP", (uint64_t)(uint32_t)uc->uc_mcontext.arm_fp);
    add_reg_safe(c, "IP", (uint64_t)(uint32_t)uc->uc_mcontext.arm_ip);
#else
    (void)c;
#endif
    return link_reg;
}

/* Async-signal-safe module collector reading /proc/self/maps with raw open/read/close. */
size_t shimmy_crash_collect_modules(ShimmyCrashModule *out_modules, size_t max_modules)
{
    if (!out_modules || max_modules == 0) {
        return 0;
    }
    int fd = open("/proc/self/maps", O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return 0;
    }
    ShimmyProcMapsParser parser;
    shimmy_crash_proc_maps_init(&parser);
    size_t count = 0;

    char chunk[1024];
    char line[512];
    size_t line_len = 0;
    bool discard_long = false;

    for (;;) {
        ssize_t r = read(fd, chunk, sizeof chunk);
        if (r < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (r == 0) {
            break;
        }
        for (ssize_t i = 0; i < r; ++i) {
            char ch = chunk[i];
            if (ch == '\n') {
                if (!discard_long && line_len > 0) {
                    shimmy_crash_proc_maps_feed_line(&parser, line, line_len, out_modules, max_modules, &count);
                }
                line_len = 0;
                discard_long = false;
            } else if (!discard_long) {
                if (line_len < sizeof line) {
                    line[line_len++] = ch;
                } else {
                    discard_long = true;
                }
            }
        }
    }
    if (!discard_long && line_len > 0) {
        shimmy_crash_proc_maps_feed_line(&parser, line, line_len, out_modules, max_modules, &count);
    }
    shimmy_crash_proc_maps_finish(&parser, out_modules, max_modules, &count);
    close(fd);
    return count;
}

/* Async-signal-safe fallback check: finds the readable [start, end) range in /proc/self/maps
 * containing addr, used only if /proc/self/mem cannot be opened. */
static bool find_readable_range_proc_maps(uint64_t addr, uint64_t *out_start, uint64_t *out_end)
{
    int fd = open("/proc/self/maps", O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return false;
    }
    char chunk[1024];
    char line[256];
    size_t line_len = 0;
    bool found = false;

    for (;;) {
        ssize_t r = read(fd, chunk, sizeof chunk);
        if (r < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (r == 0) {
            break;
        }
        for (ssize_t i = 0; i < r && !found; ++i) {
            char ch = chunk[i];
            if (ch == '\n') {
                size_t p = 0;
                uint64_t lo = 0;
                uint64_t hi = 0;
                bool ok = true;
                while (p < line_len && line[p] != '-') {
                    int d = (line[p] >= '0' && line[p] <= '9') ? (line[p] - '0')
                          : (line[p] >= 'a' && line[p] <= 'f') ? (10 + line[p] - 'a')
                          : (line[p] >= 'A' && line[p] <= 'F') ? (10 + line[p] - 'A')
                                                               : -1;
                    if (d < 0) {
                        ok = false;
                        break;
                    }
                    lo = (lo << 4) | (uint64_t)d;
                    ++p;
                }
                if (ok && p < line_len && line[p] == '-') {
                    ++p;
                    while (p < line_len && line[p] != ' ') {
                        int d = (line[p] >= '0' && line[p] <= '9') ? (line[p] - '0')
                              : (line[p] >= 'a' && line[p] <= 'f') ? (10 + line[p] - 'a')
                              : (line[p] >= 'A' && line[p] <= 'F') ? (10 + line[p] - 'A')
                                                                   : -1;
                        if (d < 0) {
                            ok = false;
                            break;
                        }
                        hi = (hi << 4) | (uint64_t)d;
                        ++p;
                    }
                } else {
                    ok = false;
                }
                if (ok && p + 2 < line_len && line[p] == ' ' && line[p + 1] == 'r' && addr >= lo && addr < hi) {
                    *out_start = lo;
                    *out_end = hi;
                    found = true;
                }
                line_len = 0;
            } else if (line_len < sizeof line) {
                line[line_len++] = ch;
            }
        }
        if (found) {
            break;
        }
    }
    close(fd);
    return found;
}

static void capture_stack_words_safe(ShimmyCrashCapture *c)
{
    if (!c->has_stack_pointer || c->stack_pointer < 4096u) {
        return;
    }
    uintptr_t words[SHIMMY_CRASH_MAX_STACK_WORDS];
    size_t got_words = 0;

    int mfd = open("/proc/self/mem", O_RDONLY | O_CLOEXEC);
    if (mfd >= 0) {
        off_t off = (off_t)c->stack_pointer;
        if (off > 0 && (uint64_t)off == c->stack_pointer) {
            ssize_t r = pread(mfd, words, sizeof words, off);
            if (r >= (ssize_t)sizeof(uintptr_t)) {
                got_words = (size_t)r / sizeof(uintptr_t);
            } else {
                for (size_t i = 0; i < SHIMMY_CRASH_MAX_STACK_WORDS; ++i) {
                    uint64_t a = c->stack_pointer + (uint64_t)(i * sizeof(uintptr_t));
                    off_t wi = (off_t)a;
                    if (wi <= 0 || (uint64_t)wi != a) {
                        break;
                    }
                    uintptr_t w = 0;
                    if (pread(mfd, &w, sizeof w, wi) != (ssize_t)sizeof w) {
                        break;
                    }
                    words[got_words++] = w;
                }
            }
        }
        close(mfd);
    } else {
        uint64_t r_start = 0;
        uint64_t r_end = 0;
        if (find_readable_range_proc_maps(c->stack_pointer, &r_start, &r_end)) {
            for (size_t i = 0; i < SHIMMY_CRASH_MAX_STACK_WORDS; ++i) {
                uint64_t a = c->stack_pointer + (uint64_t)(i * sizeof(uintptr_t));
                if (a < r_start || a + sizeof(uintptr_t) > r_end) {
                    break;
                }
                uintptr_t w = 0;
                const unsigned char *src = (const unsigned char *)(uintptr_t)a;
                unsigned char *dst = (unsigned char *)&w;
                for (size_t b = 0; b < sizeof w; ++b) {
                    dst[b] = src[b];
                }
                words[got_words++] = w;
            }
        }
    }

    for (size_t i = 0; i < got_words && i < SHIMMY_CRASH_MAX_STACK_WORDS; ++i) {
        shimmy_crash_resolve_address((uint64_t)words[i], c->modules, c->module_count, &c->stack_words[i]);
        c->stack_word_count++;
    }
}

#if defined(__ANDROID__) || (!defined(__GLIBC__) && (defined(__GNUC__) || defined(__clang__)))
typedef struct {
    uint64_t *addrs;
    size_t max_frames;
    size_t count;
} UnwindState;

static _Unwind_Reason_Code unwind_cb(struct _Unwind_Context *ctx, void *arg)
{
    UnwindState *st = (UnwindState *)arg;
    if (st->count >= st->max_frames)
        return _URC_END_OF_STACK;
    uintptr_t ip = _Unwind_GetIP(ctx);
    if (ip != 0)
        st->addrs[st->count++] = (uint64_t)ip;
    return _URC_NO_REASON;
}
#endif

size_t shimmy_crash_capture_backtrace(uint64_t *out_addrs, size_t max_frames)
{
    if (!out_addrs || max_frames == 0) {
        return 0;
    }
    if (max_frames > SHIMMY_CRASH_MAX_BACKTRACE) {
        max_frames = SHIMMY_CRASH_MAX_BACKTRACE;
    }
#if defined(__ANDROID__) || (!defined(__GLIBC__) && (defined(__GNUC__) || defined(__clang__)))
    UnwindState st = {out_addrs, max_frames, 0};
    _Unwind_Backtrace(unwind_cb, &st);
    return st.count;
#elif defined(__GLIBC__)
    void *raw[SHIMMY_CRASH_MAX_BACKTRACE];
    int n = backtrace(raw, (int)max_frames);
    if (n <= 0) {
        return 0;
    }
    size_t count = (size_t)n;
    if (count > max_frames) {
        count = max_frames;
    }
    for (size_t i = 0; i < count; ++i) {
        out_addrs[i] = (uint64_t)(uintptr_t)raw[i];
    }
    return count;
#else
    return 0;
#endif
}

static void append_bt_frame(ShimmyCrashCapture *c, uint64_t addr)
{
    if (c->backtrace_count >= SHIMMY_CRASH_MAX_BACKTRACE) {
        return;
    }
    if (c->backtrace_count > 0 && c->backtrace[c->backtrace_count - 1].address == addr) {
        return;
    }
    shimmy_crash_resolve_address(addr, c->modules, c->module_count, &c->backtrace[c->backtrace_count++]);
}

static void capture_crash_backtrace_safe(ShimmyCrashCapture *c, uint64_t link_reg)
{
    if (c->has_program_counter) {
        append_bt_frame(c, c->program_counter);
        /* On a NULL function pointer jump (PC=0x0), pin the direct caller right away:
         * on x86/x86_64 it sits at [SP+0x00]; on ARM/ARM64 it sits in LR. */
        if (c->program_counter == 0) {
#if defined(__x86_64__) || defined(__i386__)
            if (c->stack_word_count > 0 && c->stack_words[0].address != 0) {
                append_bt_frame(c, c->stack_words[0].address);
            }
#elif defined(__aarch64__) || defined(__arm__)
            if (link_reg != 0)
                append_bt_frame(c, link_reg);
#else
            (void)link_reg;
#endif
        }
    }
    (void)link_reg;

    uint64_t raw[SHIMMY_CRASH_MAX_BACKTRACE];
    size_t n = shimmy_crash_capture_backtrace(raw, SHIMMY_CRASH_MAX_BACKTRACE);
    for (size_t i = 0; i < n && c->backtrace_count < SHIMMY_CRASH_MAX_BACKTRACE; ++i) {
        if (c->has_program_counter && raw[i] == c->program_counter) {
            continue;
        }
        append_bt_frame(c, raw[i]);
    }
}

/* Puts the earlier alternate signal stack back. */
static void drop_alt_stack(void)
{
    if (g.alt_stack_set) {
        sigaltstack(&g.old_alt_stack, NULL);
        g.alt_stack_set = false;
    }
    free(g.alt_stack_mem);
    g.alt_stack_mem = NULL;
}

static size_t signal_index(int sig)
{
    for (size_t i = 0; i < SIGNAL_COUNT; ++i) {
        if (k_signals[i] == sig) {
            return i;
        }
    }
    return SIGNAL_COUNT;
}

static void write_all(int fd, const char *p, size_t n)
{
    while (n > 0) {
        ssize_t w = write(fd, p, n);
        if (w < 0) {
            if (errno == EINTR) {
                continue;
            }
            return;
        }
        p += w;
        n -= (size_t)w;
    }
}

static void zero_bytes(void *ptr, size_t n)
{
    unsigned char *p = (unsigned char *)ptr;
    for (size_t i = 0; i < n; ++i) {
        p[i] = 0;
    }
}

static void on_crash(int sig, siginfo_t *si, void *uctx)
{
    /* A second thread that faults while the first one writes waits for the process to end. */
    if (atomic_flag_test_and_set(&g_busy)) {
        for (;;) {
            pause();
        }
    }
    int saved_errno = errno;

    ShimmyCrashCapture *c = &g.capture;
    zero_bytes(c, sizeof *c);
    struct timespec ts;
    if (clock_gettime(CLOCK_REALTIME, &ts) == 0) {
        c->time_unix = (int64_t)ts.tv_sec;
    }
#if defined(__ANDROID__) || (defined(__GLIBC__) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 30)))
    c->thread_id = (uint64_t)gettid();
#endif
    c->signal = sig;
    c->signal_name = signal_name_safe(sig);
    c->signal_code = si ? si->si_code : 0;
    c->fault_address = si ? (uint64_t)(uintptr_t)si->si_addr : 0;

    uint64_t link_reg = capture_registers_from_ucontext(uctx, c);
    c->module_count = shimmy_crash_collect_modules(c->modules, SHIMMY_CRASH_MAX_MODULES);
    capture_stack_words_safe(c);
    capture_crash_backtrace_safe(c, link_reg);

    size_t n = shimmy_crash_compose_record(g.record, sizeof g.record, g.header, g.header_len, c);
    int fd = open(g.pending_path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd >= 0) {
        write_all(fd, g.record, n);
        close(fd);
    }

    /* Hand the signal back to whoever owned it before. An ignored fault would spin, so it
     * falls back to the default action. */
    size_t idx = signal_index(sig);
    if (idx < SIGNAL_COUNT) {
        struct sigaction prev = g.old[idx];
        if (!((unsigned)prev.sa_flags & (unsigned)SA_SIGINFO) && prev.sa_handler == SIG_IGN) {
            prev.sa_handler = SIG_DFL;
        }
        sigaction(sig, &prev, NULL);
    } else {
        struct sigaction dfl;
        zero_bytes(&dfl, sizeof dfl);
        dfl.sa_handler = SIG_DFL;
        sigaction(sig, &dfl, NULL);
    }
    errno = saved_errno;
    /* A fault re-executes the faulting instruction on return. A sent signal (abort, kill) does
     * not repeat, so it is raised again and delivered once this handler returns. */
    if ((!si || si->si_code <= 0) && raise(sig) != 0) {
        _exit(128 + sig);
    }
}

static int find_exe_base(struct dl_phdr_info *info, size_t size, void *data)
{
    (void)size;
    /* The first object dl_iterate_phdr reports is the main executable. */
    *(uint64_t *)data = (uint64_t)info->dlpi_addr;
    return 1;
}

static bool spawn_helper(const ShimmyCrashConfig *cfg, char *err, size_t err_cap)
{
    (void)cfg;
#if !SHIMMY_HAS_POSIX_SPAWN
    set_err(err, err_cap, "crash: helper spawn requires Android API 28 or newer");
    return false;
#else
    char exe[SHIMMY_CRASH_PATH_MAX];
    if (!shimmy_paths_binary_path(exe, sizeof exe)) {
        set_err(err, err_cap, "crash: cannot read the executable path for the helper");
        return false;
    }
    int fds[2];
    if (pipe(fds) != 0) {
        set_err(err, err_cap, "crash: cannot create the helper pipe");
        return false;
    }
    /* Both ends close on exec, so no later child of the game holds the game alive for the helper.
     * The read end moves above the standard descriptors before posix_spawn duplicates it. */
    int rfd = fcntl(fds[0], F_DUPFD_CLOEXEC, HELPER_FD_MIN);
    close(fds[0]);
    fcntl(fds[1], F_SETFD, FD_CLOEXEC);
    if (rfd < 0) {
        close(fds[1]);
        set_err(err, err_cap, "crash: cannot prepare the helper pipe");
        return false;
    }
    int helper_fd = rfd + 1;
    char fd_arg[16];
    char pid_arg[24];
    shimmy_format_clip(fd_arg, sizeof fd_arg, "%d", helper_fd);
    shimmy_format_clip(pid_arg, sizeof pid_arg, "%ld", (long)getpid());

    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_adddup2(&fa, rfd, helper_fd);
    static char helper_flag[] = SHIMMY_CRASH_HELPER_FLAG;
    char *argv[] = {exe, helper_flag, fd_arg, pid_arg, NULL};
    pid_t pid = 0;
    int rc = posix_spawn(&pid, exe, &fa, NULL, argv, environ);
    posix_spawn_file_actions_destroy(&fa);
    close(rfd);
    if (rc != 0) {
        close(fds[1]);
        shimmy_format_clip(err, err_cap, "crash: cannot start the helper: %s", strerror(rc));
        return false;
    }
    g.helper_write_fd = fds[1];
    return true;
#endif
}

bool shimmy_crash_install(const ShimmyCrashConfig *cfg, char *err, size_t err_cap)
{
    if (g.in_helper) {
        set_err(err, err_cap, "crash: the helper never installs a second capture");
        return false;
    }
    if (g.installed) {
        set_err(err, err_cap, "crash: capture is already installed");
        return false;
    }
    if (!cfg || !cfg->desc || !cfg->crash_dir || !cfg->crash_dir[0]) {
        set_err(err, err_cap, "crash: missing descriptor or crash folder");
        return false;
    }
    if (!shimmy_desktop_mkdir_p(cfg->crash_dir, err, err_cap)) {
        return false;
    }

    char name[64];
    shimmy_format_clip(name, sizeof name, SHIMMY_CRASH_PENDING_PREFIX "%ld" SHIMMY_CRASH_PENDING_SUFFIX, (long)getpid());
    if (!shimmy_fs_join(g.pending_path, sizeof g.pending_path, cfg->crash_dir, name)) {
        set_err(err, err_cap, "crash: crash folder path is too long");
        return false;
    }

    struct utsname u;
    char os[SHIMMY_CRASH_FIELD_MAX] = "unknown";
    char arch[32] = "unknown";
    if (uname(&u) == 0) {
        shimmy_format_clip(os, sizeof os, "%s %s", u.sysname, u.release);
        shimmy_format_clip(arch, sizeof arch, "%.31s", u.machine);
    }
    char exe[SHIMMY_CRASH_PATH_MAX] = "";
    shimmy_paths_binary_path(exe, sizeof exe);
    uint64_t base = 0;
    dl_iterate_phdr(find_exe_base, &base);
#if defined(__ANDROID__)
    const char *platform = "android";
#else
    const char *platform = "linux";
#endif
    g.header_len = shimmy_crash_build_header(cfg->desc, cfg->build_commit, platform, os, arch, exe, (uint64_t)getpid(),
                                             base, g.header, sizeof g.header);
    if (g.header_len == 0) {
        set_err(err, err_cap, "crash: record header does not fit");
        return false;
    }

    /* Preload libgcc_s / unwinder tables once at install time while healthy so the signal handler
     * never triggers lazy dlopen() during a crash. Zero normal execution overhead. */
    uint64_t warm[1];
    (void)shimmy_crash_capture_backtrace(warm, 1);

    g.alt_stack_mem = malloc(ALT_STACK_SIZE);
    stack_t ss;
    memset(&ss, 0, sizeof ss);
    ss.ss_sp = g.alt_stack_mem;
    ss.ss_size = ALT_STACK_SIZE;
    if (!g.alt_stack_mem || sigaltstack(&ss, &g.old_alt_stack) != 0) {
        /* Without its own stack the handler cannot record a stack overflow. */
        drop_alt_stack();
        set_err(err, err_cap, "crash: cannot set up the signal stack");
        return false;
    }
    g.alt_stack_set = true;

    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = on_crash;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigfillset(&sa.sa_mask);
    for (size_t i = 0; i < SIGNAL_COUNT; ++i) {
        if (sigaction(k_signals[i], &sa, &g.old[i]) != 0) {
            for (size_t j = 0; j < i; ++j) {
                sigaction(k_signals[j], &g.old[j], NULL);
            }
            drop_alt_stack();
            set_err(err, err_cap, "crash: cannot install the signal handler");
            return false;
        }
    }
    g.installed = true;

    if (cfg->present == SHIMMY_CRASH_PRESENT_HELPER && !spawn_helper(cfg, err, err_cap)) {
        /* Capture stays on. The next start still shows the report. */
        (void)fprintf(stderr, "%s. The report shows on the next start instead.\n", err ? err : "helper failed");
    }
    return true;
}

void shimmy_crash_uninstall(void)
{
    if (!g.installed) {
        return;
    }
    for (size_t i = 0; i < SIGNAL_COUNT; ++i) {
        sigaction(k_signals[i], &g.old[i], NULL);
    }
    drop_alt_stack();
    if (g.helper_write_fd >= 0) {
        close(g.helper_write_fd);
        g.helper_write_fd = -1;
    }
    g.installed = false;
    g.pending_path[0] = '\0';
}

const char *shimmy_crash_pending_path(void)
{
    return g.pending_path;
}

int shimmy_crash_helper_main(int argc, char **argv, const ShimmyCrashConfig *cfg)
{
    if (argc < 4 || !argv || !argv[1] || strcmp(argv[1], SHIMMY_CRASH_HELPER_FLAG) != 0) {
        return -1;
    }
    g.in_helper = true;
    char *end = NULL;
    long fd = strtol(argv[2], &end, 10);
    if (!end || *end || fd < 0 || fd > 65535) {
        (void)fprintf(stderr, "crash helper got a bad descriptor argument\n");
        return 2;
    }
    /* The game never writes to the pipe. End of file means the game process is gone. */
    char b;
    for (;;) {
        ssize_t r = read((int)fd, &b, 1);
        if (r == 0) {
            break;
        }
        if (r < 0 && errno != EINTR) {
            break;
        }
    }
    close((int)fd);
    if (!cfg) {
        return 0;
    }
    shimmy_crash_check_pending(cfg);
    return 0;
}

#endif
