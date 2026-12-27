/* SPDX-License-Identifier: MIT */
/* The start of a game on a fake ShimmyPosix table. No process starts. The fork answers come from the
 * test, so the parent side and both children run as plain calls. */
#include "shimmy/desktop.h"
#include "shimmy_posix.h"
#include "must_format.h"

#include <errno.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { FD_READ = 40, FD_WRITE = 41, GAME_PARENT = 100, EXIT_SENT = 127 };

static struct {
    pid_t forks[2];
    int fork_count;
    bool pipe_fails;
    int cause_read;
    bool closed_read;
    bool closed_write;
    int cloexec;
    pid_t reaped;
    int cause_sent;
    int exit_code;
    int exec_count;
    char program[1024];
    bool argv_alone;
    char folder[1024];
    bool folder_missing;
    jmp_buf ended;
} k;

static int kernel_open_pipe(int ends[2])
{
    if (k.pipe_fails) {
        errno = EMFILE;
        return -1;
    }
    ends[0] = FD_READ;
    ends[1] = FD_WRITE;
    return 0;
}

static pid_t kernel_fork_child(void)
{
    pid_t next = k.forks[k.fork_count++];
    if (next < 0) {
        errno = EAGAIN;
    }
    return next;
}

static int kernel_close_on_exec(int fd)
{
    (void)fd;
    k.cloexec++;
    return 0;
}

static ssize_t kernel_read_fd(int fd, void *out, size_t cap)
{
    if (fd != FD_READ || !k.cause_read || cap < sizeof k.cause_read) {
        return 0;
    }
    memcpy(out, &k.cause_read, sizeof k.cause_read);
    return (ssize_t)sizeof k.cause_read;
}

static ssize_t kernel_write_fd(int fd, const void *data, size_t len)
{
    if (fd == FD_WRITE && len == sizeof k.cause_sent) {
        memcpy(&k.cause_sent, data, len);
    }
    return (ssize_t)len;
}

static void kernel_close_fd(int fd)
{
    k.closed_read = k.closed_read || fd == FD_READ;
    k.closed_write = k.closed_write || fd == FD_WRITE;
}

static pid_t kernel_wait_for(pid_t pid)
{
    k.reaped = pid;
    return pid;
}

static int kernel_change_dir(const char *dir)
{
    must_format(k.folder, sizeof k.folder, "%s", dir);
    if (k.folder_missing) {
        errno = ENOENT;
        return -1;
    }
    return 0;
}

static void kernel_run_program(const char *program, char *const argv[])
{
    k.exec_count++;
    must_format(k.program, sizeof k.program, "%s", program);
    k.argv_alone = argv[0] && !argv[1];
    errno = EACCES;
}

static void kernel_leave(int code)
{
    k.exit_code = code;
    longjmp(k.ended, 1);
}

static const ShimmyPosix k_kernel = {
    .open_pipe = kernel_open_pipe,
    .fork_child = kernel_fork_child,
    .close_on_exec = kernel_close_on_exec,
    .read_fd = kernel_read_fd,
    .write_fd = kernel_write_fd,
    .close_fd = kernel_close_fd,
    .wait_for = kernel_wait_for,
    .change_dir = kernel_change_dir,
    .run_program = kernel_run_program,
    .leave = kernel_leave,
};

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

#define GAME "/games/Tom & Jerry's \"Best\" Game/run game"
#define FOLDER "/games/Tom & Jerry's \"Best\" Game"

static const char k_exec[] = "\"/games/Tom & Jerry's \\\\\"Best\\\\\" Game/run game\"";

static void reset(void)
{
    memset(&k, 0, sizeof k);
}

/* The parent: the pipe says nothing when exec succeeded. */
static void test_start(void)
{
    reset();
    k.forks[0] = GAME_PARENT;
    char err[256] = {0};
    check(shimmy_desktop_launch_binary(k_exec, FOLDER, err, sizeof err), "a started game answers true");
    check(k.cloexec == 2, "both pipe ends close on exec");
    check(k.reaped == GAME_PARENT, "the first child is reaped");
    check(k.closed_read && k.closed_write, "the pipe is closed");
}

/* The children: the first one forks the game and ends, the second one runs it. */
static void test_children(void)
{
    char err[256] = {0};
    reset();
    k.forks[1] = GAME_PARENT;
    if (setjmp(k.ended) == 0) {
        (void)shimmy_desktop_launch_binary(k_exec, FOLDER, err, sizeof err);
    }
    check(k.exit_code == 0 && k.exec_count == 0, "the first child ends at once, so nobody reaps the game");

    reset();
    if (setjmp(k.ended) == 0) {
        (void)shimmy_desktop_launch_binary(k_exec, FOLDER, err, sizeof err);
    }
    check(k.exec_count == 1 && strcmp(k.program, GAME) == 0, "the quoted Exec value runs the path it names");
    check(k.argv_alone, "the game starts with zero arguments");
    check(strcmp(k.folder, FOLDER) == 0, "the game starts in its working folder");
    check(k.cause_sent == EACCES && k.exit_code == EXIT_SENT, "a failed exec sends its cause to the parent");

    reset();
    k.folder_missing = true;
    if (setjmp(k.ended) == 0) {
        (void)shimmy_desktop_launch_binary(k_exec, "/games/none", err, sizeof err);
    }
    check(k.exec_count == 0 && k.cause_sent == ENOENT, "a missing working folder stops before exec");
}

static void test_refusals(void)
{
    char err[256] = {0};
    reset();
    check(!shimmy_desktop_launch_binary("/bin/true --install", FOLDER, err, sizeof err), "launch refuses an argument");
    check(k.fork_count == 0, "and starts nothing");

    reset();
    k.forks[0] = GAME_PARENT;
    k.cause_read = ENOENT;
    err[0] = '\0';
    check(!shimmy_desktop_launch_binary(k_exec, FOLDER, err, sizeof err) && strcmp(err, strerror(ENOENT)) == 0,
          "the cause the child sent is reported");

    reset();
    k.forks[0] = -1;
    err[0] = '\0';
    check(!shimmy_desktop_launch_binary(k_exec, FOLDER, err, sizeof err) && err[0], "a failed fork is reported");
    check(k.closed_read && k.closed_write, "and leaves no pipe");

    reset();
    k.pipe_fails = true;
    err[0] = '\0';
    check(!shimmy_desktop_launch_binary(k_exec, FOLDER, err, sizeof err) && err[0], "a failed pipe is reported");
}

int main(void)
{
    shimmy_posix_use(&k_kernel);
    test_start();
    test_children();
    test_refusals();
    shimmy_posix_use(NULL);
    printf("test_shimmy_launch: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
