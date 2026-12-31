/* SPDX-License-Identifier: MIT */
/* Real traps in a child process with the real capture. Alone, the trap writes the record and ends the
 * child. Under a tracer, which is how a debugger holds a process, the tracer stops on the trap before
 * the handler runs, and passing the signal on lets the capture finish. */
#include "shimmy/crash.h"
#include "shimmy_fs.h"
#include "must_format.h"

#include <inttypes.h>
#include <signal.h>
#include <stddef.h>
#include <stdio.h>
#include <sys/ptrace.h>
#include <sys/resource.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#if defined(__aarch64__)
#define BREAKPOINT() __asm__ volatile("brk #0")
#define BOUNDS_SIGNAL SIGTRAP
#elif defined(__x86_64__) || defined(__i386__)
#define BREAKPOINT() __asm__ volatile("int3")
#define BOUNDS_SIGNAL SIGILL
#elif defined(__arm__)
#define BREAKPOINT() __asm__ volatile("bkpt #0")
#define BOUNDS_SIGNAL SIGILL
#else
#error "test_crash_trap knows no trap instruction for this processor"
#endif

/* The sanitizer build reports a bad index in words and traps nothing. */
#if defined(__SANITIZE_ADDRESS__)
#define HAS_BOUNDS_TRAP 0
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define HAS_BOUNDS_TRAP 0
#endif
#endif
#if !defined(HAS_BOUNDS_TRAP)
#define HAS_BOUNDS_TRAP 1
#endif

enum { TABLE = 4, MOST_STOPS = 8, CHILD_REFUSED = 2, CHILD_RAN_ON = 3, RECORD_BYTES = 32768 };

typedef enum { TRAP_BOUNDS, TRAP_BREAKPOINT } Trap;

static int g_failures;
static int g_checks;

static void check(int cond, const char *what)
{
    ++g_checks;
    if (!cond) {
        ++g_failures;
        (void)fprintf(stderr, "FAIL: %s\n", what);
    }
}

static const ShimmyGameDescriptor k_desc = {.id = "sample", .title = "Sample Game", .version = "1.2.0"};

/* Reads one past the end of a table, which the lint profile turns into a trap. */
static void read_past_the_end(void)
{
    static const int table[TABLE] = {1, 2, 3, 4};
    volatile size_t at = TABLE;
    volatile int sink = table[at];
    (void)sink;
}

/* The game: installs the capture, takes a tracer when asked and runs into the trap. */
static void run_game(const char *dir, Trap trap, bool traced)
{
    const struct rlimit no_core = {0, 0};
    (void)setrlimit(RLIMIT_CORE, &no_core);
    ShimmyCrashConfig cfg = {&k_desc, dir, NULL, SHIMMY_CRASH_PRESENT_NEXT_START, true, "trap-test"};
    char err[256];
    if (!shimmy_crash_install(&cfg, err, sizeof err) || (traced && ptrace(PTRACE_TRACEME, 0, 0L, 0L) != 0)) {
        _exit(CHILD_REFUSED);
    }
    if (trap == TRAP_BOUNDS) {
        read_past_the_end();
    } else {
        BREAKPOINT();
    }
    _exit(CHILD_RAN_ON);
}

/* Passes every stop of the traced game on to it and answers how it ended. The first stop is the
 * trap itself, seen before the game has written anything. */
static int debug_game(pid_t game, const char *record, int wanted)
{
    int status = 0;
    int stops = 0;
    while (waitpid(game, &status, 0) == game && WIFSTOPPED(status) && stops < MOST_STOPS) {
        if (stops == 0) {
            check(WSTOPSIG(status) == wanted, "the debugger stops on the trap signal");
            check(!shimmy_fs_exists(record), "the debugger holds the game before the handler runs");
        }
        ++stops;
        (void)ptrace(PTRACE_CONT, game, 0L, (long)WSTOPSIG(status));
    }
    check(stops > 0, "the debugger saw the trap");
    return status;
}

static void run_case(const char *dir, Trap trap, bool traced, int wanted)
{
    (void)fflush(NULL);
    pid_t game = fork();
    if (game == 0) {
        run_game(dir, trap, traced);
    }
    check(game > 0, "the game starts");
    if (game <= 0) {
        return;
    }
    char record[SHIMMY_CRASH_PATH_MAX];
    must_format(record, sizeof record, "%s/" SHIMMY_CRASH_PENDING_PREFIX "%" PRIdMAX SHIMMY_CRASH_PENDING_SUFFIX,
                dir, (intmax_t)game);
    int status = 0;
    if (traced) {
        status = debug_game(game, record, wanted);
    } else {
        check(waitpid(game, &status, 0) == game, "the game ends");
    }
    check(WIFSIGNALED(status) && WTERMSIG(status) == wanted, "the trap still ends the game with its signal");

    static char text[RECORD_BYTES];
    ShimmyCrashRecord parsed;
    check(shimmy_fs_read_text(record, text, sizeof text) > 0 && shimmy_crash_parse_record(text, &parsed) &&
              parsed.signal == wanted,
          "the crash left a record naming the signal, which the dialog shows");
    (void)remove(record);
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        (void)fprintf(stderr, "usage: test_crash_trap <scratch folder>\n");
        return 1;
    }
    for (int traced = 0; traced <= 1; ++traced) {
        run_case(argv[1], TRAP_BREAKPOINT, traced != 0, SIGTRAP);
        if (HAS_BOUNDS_TRAP) {
            run_case(argv[1], TRAP_BOUNDS, traced != 0, BOUNDS_SIGNAL);
        }
    }
    printf("test_crash_trap: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
