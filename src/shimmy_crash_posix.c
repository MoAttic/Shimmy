/* SPDX-License-Identifier: MIT */
/* POSIX crash capture and the pre-spawned helper.
 *
 * Everything that can fail or allocate happens in shimmy_crash_install while the process is
 * healthy. The signal handler only composes one record into a static buffer, writes it with
 * open, write and close, restores the previous disposition and lets the signal continue. It never
 * forks, execs, allocates, takes a lock, touches stdio or shows UI. */
#if !defined(_WIN32)

#define _GNU_SOURCE

#include "shimmy/crash.h"
#include "shimmy/desktop.h"
#include "shimmy/paths.h"
#include "shimmy_crash_internal.h"
#include "shimmy_fs.h"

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

#if SHIMMY_HAS_POSIX_SPAWN
extern char **environ;

#define HELPER_FD_MIN 10
#endif
#define ALT_STACK_SIZE (128 * 1024)

static const int k_signals[] = {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT};
#define SIGNAL_COUNT (sizeof k_signals / sizeof k_signals[0])

static struct {
    bool installed;
    bool in_helper;
    char pending_path[SHIMMY_CRASH_PATH_MAX];
    char header[4096];
    size_t header_len;
    char record[8192];
    struct sigaction old[SIGNAL_COUNT];
    void *alt_stack_mem;
    stack_t old_alt_stack;
    bool alt_stack_set;
    int helper_write_fd;
    pid_t helper_pid;
} g = {.helper_write_fd = -1};

static atomic_flag g_busy = ATOMIC_FLAG_INIT;

static void set_err(char *err, size_t cap, const char *msg)
{
    if (err && cap)
        snprintf(err, cap, "%s", msg);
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

static uint64_t program_counter_of(void *uctx, bool *has)
{
    *has = false;
    if (!uctx)
        return 0;
#if defined(__linux__) && defined(__x86_64__)
    *has = true;
    return (uint64_t)((ucontext_t *)uctx)->uc_mcontext.gregs[REG_RIP];
#elif defined(__linux__) && defined(__i386__)
    *has = true;
    return (uint64_t)(uint32_t)((ucontext_t *)uctx)->uc_mcontext.gregs[REG_EIP];
#elif defined(__linux__) && defined(__aarch64__)
    *has = true;
    return (uint64_t)((ucontext_t *)uctx)->uc_mcontext.pc;
#elif defined(__linux__) && defined(__arm__)
    *has = true;
    return (uint64_t)((ucontext_t *)uctx)->uc_mcontext.arm_pc;
#else
    return 0;
#endif
}

static size_t signal_index(int sig)
{
    for (size_t i = 0; i < SIGNAL_COUNT; ++i)
        if (k_signals[i] == sig)
            return i;
    return SIGNAL_COUNT;
}

static void write_all(int fd, const char *p, size_t n)
{
    while (n > 0) {
        ssize_t w = write(fd, p, n);
        if (w < 0) {
            if (errno == EINTR)
                continue;
            return;
        }
        p += w;
        n -= (size_t)w;
    }
}

static void on_crash(int sig, siginfo_t *si, void *uctx)
{
    /* A second thread that faults while the first one writes waits for the process to end. */
    if (atomic_flag_test_and_set(&g_busy)) {
        for (;;)
            pause();
    }
    int saved_errno = errno;

    ShimmyCrashCapture c;
    memset(&c, 0, sizeof c);
    struct timespec ts;
    if (clock_gettime(CLOCK_REALTIME, &ts) == 0)
        c.time_unix = (int64_t)ts.tv_sec;
#if defined(__ANDROID__) || (defined(__GLIBC__) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 30)))
    c.thread_id = (uint64_t)gettid();
#endif
    c.signal = sig;
    c.signal_name = signal_name_safe(sig);
    c.signal_code = si ? si->si_code : 0;
    c.fault_address = si ? (uint64_t)(uintptr_t)si->si_addr : 0;
    c.program_counter = program_counter_of(uctx, &c.has_program_counter);

    size_t n = shimmy_crash_compose_record(g.record, sizeof g.record, g.header, g.header_len, &c);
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
        if (!(prev.sa_flags & SA_SIGINFO) && prev.sa_handler == SIG_IGN)
            prev.sa_handler = SIG_DFL;
        sigaction(sig, &prev, NULL);
    } else {
        struct sigaction dfl;
        memset(&dfl, 0, sizeof dfl);
        dfl.sa_handler = SIG_DFL;
        sigaction(sig, &dfl, NULL);
    }
    errno = saved_errno;
    /* A fault re-executes the faulting instruction on return. A sent signal (abort, kill) does
     * not repeat, so it is raised again and delivered once this handler returns. */
    if (!si || si->si_code <= 0)
        raise(sig);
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
    snprintf(fd_arg, sizeof fd_arg, "%d", helper_fd);
    snprintf(pid_arg, sizeof pid_arg, "%ld", (long)getpid());

    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_adddup2(&fa, rfd, helper_fd);
    char *argv[] = {exe, (char *)SHIMMY_CRASH_HELPER_FLAG, fd_arg, pid_arg, NULL};
    pid_t pid = 0;
    int rc = posix_spawn(&pid, exe, &fa, NULL, argv, environ);
    posix_spawn_file_actions_destroy(&fa);
    close(rfd);
    if (rc != 0) {
        close(fds[1]);
        snprintf(err, err_cap, "crash: cannot start the helper: %s", strerror(rc));
        return false;
    }
    g.helper_write_fd = fds[1];
    g.helper_pid = pid;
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
    if (!shimmy_desktop_mkdir_p(cfg->crash_dir, err, err_cap))
        return false;

    char name[64];
    snprintf(name, sizeof name, SHIMMY_CRASH_PENDING_PREFIX "%ld" SHIMMY_CRASH_PENDING_SUFFIX, (long)getpid());
    if (!shimmy_fs_join(g.pending_path, sizeof g.pending_path, cfg->crash_dir, name)) {
        set_err(err, err_cap, "crash: crash folder path is too long");
        return false;
    }

    struct utsname u;
    char os[SHIMMY_CRASH_FIELD_MAX] = "unknown";
    char arch[32] = "unknown";
    if (uname(&u) == 0) {
        snprintf(os, sizeof os, "%s %s", u.sysname, u.release);
        snprintf(arch, sizeof arch, "%.31s", u.machine);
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
    g.header_len = shimmy_crash_build_header(cfg->desc, platform, os, arch, exe, (uint64_t)getpid(), base, g.header,
                                             sizeof g.header);
    if (g.header_len == 0) {
        set_err(err, err_cap, "crash: record header does not fit");
        return false;
    }

    g.alt_stack_mem = malloc(ALT_STACK_SIZE);
    if (g.alt_stack_mem) {
        stack_t ss;
        memset(&ss, 0, sizeof ss);
        ss.ss_sp = g.alt_stack_mem;
        ss.ss_size = ALT_STACK_SIZE;
        if (sigaltstack(&ss, &g.old_alt_stack) == 0)
            g.alt_stack_set = true;
    }

    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = on_crash;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigfillset(&sa.sa_mask);
    for (size_t i = 0; i < SIGNAL_COUNT; ++i) {
        if (sigaction(k_signals[i], &sa, &g.old[i]) != 0) {
            for (size_t j = 0; j < i; ++j)
                sigaction(k_signals[j], &g.old[j], NULL);
            set_err(err, err_cap, "crash: cannot install the signal handler");
            return false;
        }
    }
    g.installed = true;

    if (cfg->present == SHIMMY_CRASH_PRESENT_HELPER && !spawn_helper(cfg, err, err_cap)) {
        /* Capture stays on. The next start still shows the report. */
        fprintf(stderr, "shimmy: %s. The report shows on the next start instead.\n", err ? err : "helper failed");
    }
    return true;
}

void shimmy_crash_uninstall(void)
{
    if (!g.installed)
        return;
    for (size_t i = 0; i < SIGNAL_COUNT; ++i)
        sigaction(k_signals[i], &g.old[i], NULL);
    if (g.alt_stack_set) {
        sigaltstack(&g.old_alt_stack, NULL);
        g.alt_stack_set = false;
    }
    free(g.alt_stack_mem);
    g.alt_stack_mem = NULL;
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
    if (argc < 4 || !argv || !argv[1] || strcmp(argv[1], SHIMMY_CRASH_HELPER_FLAG) != 0)
        return -1;
    g.in_helper = true;
    char *end = NULL;
    long fd = strtol(argv[2], &end, 10);
    if (!end || *end || fd < 0 || fd > 65535) {
        fprintf(stderr, "shimmy: crash helper got a bad descriptor argument\n");
        return 2;
    }
    /* The game never writes to the pipe. End of file means the game process is gone. */
    char b;
    for (;;) {
        ssize_t r = read((int)fd, &b, 1);
        if (r == 0)
            break;
        if (r < 0 && errno != EINTR)
            break;
    }
    close((int)fd);
    if (!cfg)
        return 0;
    shimmy_crash_check_pending(cfg);
    return 0;
}

#endif
