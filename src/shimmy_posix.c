/* SPDX-License-Identifier: MIT */
/* The operating system behind the ShimmyPosix table. */
#if !defined(_WIN32)

#include "shimmy_posix.h"
#include "host/shimmy_host_env.h"

#include <errno.h>
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>

#if !defined(__ANDROID__) || __ANDROID_API__ >= 28
#define SHIMMY_SYSTEM_SPAWN 1
#include <spawn.h>
#else
#define SHIMMY_SYSTEM_SPAWN 0
#endif

/** Mode of a crash record. */
enum { RECORD_MODE = 0600 };

/** Opens a pipe. */
static int system_open_pipe(int ends[2])
{
    return pipe(ends);
}

/** Forks this process. */
static pid_t system_fork_child(void)
{
    return fork();
}

/** Closes a descriptor when a program replaces this one. */
static int system_close_on_exec(int fd)
{
    return fcntl(fd, F_SETFD, FD_CLOEXEC);
}

/** Copies a descriptor to floor or above. */
static int system_lift_fd(int fd, int floor)
{
    return fcntl(fd, F_DUPFD_CLOEXEC, floor);
}

/** Reads from a descriptor. */
static ssize_t system_read_fd(int fd, void *out, size_t cap)
{
    return read(fd, out, cap);
}

/** Reads from a place, refusing one the file offset cannot hold. */
static ssize_t system_read_at(int fd, ShimmyPosixRead into, uint64_t at)
{
    off_t off = (off_t)at;
    if (off <= 0 || (uint64_t)off != at) {
        return -1;
    }
    return pread(fd, into.out, into.cap, off);
}

/** Writes to a descriptor. */
static ssize_t system_write_fd(int fd, const void *data, size_t len)
{
    return write(fd, data, len);
}

/** Opens a file to read. */
static int system_open_read(const char *path)
{
    return open(path, O_RDONLY | O_CLOEXEC);
}

/** Opens a private record file. */
static int system_open_record(const char *path)
{
    return open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, RECORD_MODE);
}

/** Closes a descriptor. */
static void system_close_fd(int fd)
{
    close(fd);
}

/** Waits for a child to end. */
static pid_t system_wait_for(pid_t pid)
{
    return waitpid(pid, NULL, 0);
}

/** Changes the working folder. */
static int system_change_dir(const char *dir)
{
    return chdir(dir);
}

/** Replaces this program. */
static void system_run_program(const char *program, char *const argv[])
{
    execv(program, argv);
}

/** Ends this process at once. */
static void system_leave(int code)
{
    _exit(code);
}

/** Starts a program with one descriptor handed on. */
static int system_spawn(const ShimmyPosixProgram *program, pid_t *pid)
{
#if SHIMMY_SYSTEM_SPAWN
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, program->from_fd, program->as_fd);
    int rc = posix_spawn(pid, program->program, &actions, NULL, program->argv, shimmy_host_environ());
    posix_spawn_file_actions_destroy(&actions);
    return rc;
#else
    (void)program;
    (void)pid;
    return ENOSYS;
#endif
}

/** Sets the action of a signal. */
static int system_set_action(int sig, const struct sigaction *act, struct sigaction *old)
{
    return sigaction(sig, act, old);
}

/** Sets the signal stack. */
static int system_set_stack(const stack_t *next, stack_t *old)
{
    return sigaltstack(next, old);
}

/** Sends a signal to this thread. */
static int system_raise_signal(int sig)
{
    return raise(sig);
}

static const ShimmyPosix k_system = {
    .open_pipe = system_open_pipe,
    .fork_child = system_fork_child,
    .close_on_exec = system_close_on_exec,
    .lift_fd = system_lift_fd,
    .read_fd = system_read_fd,
    .read_at = system_read_at,
    .write_fd = system_write_fd,
    .open_read = system_open_read,
    .open_record = system_open_record,
    .close_fd = system_close_fd,
    .wait_for = system_wait_for,
    .change_dir = system_change_dir,
    .run_program = system_run_program,
    .leave = system_leave,
    .spawn = system_spawn,
    .set_action = system_set_action,
    .set_stack = system_set_stack,
    .raise_signal = system_raise_signal,
};

static const ShimmyPosix *g_table = &k_system;

void shimmy_posix_use(const ShimmyPosix *table)
{
    g_table = table ? table : &k_system;
}

const ShimmyPosix *shimmy_posix(void)
{
    return g_table;
}

#else
/* Windows has no table: its game start and crash capture call Win32. */
typedef int shimmy_posix_unused;
#endif
