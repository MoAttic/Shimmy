/* SPDX-License-Identifier: MIT */
/* The process and signal calls of a POSIX system that the game start and the crash capture make.
 * Every one goes through a ShimmyPosix table, so a test can put a fake kernel behind them. Reading
 * the table is async-signal-safe. */
#ifndef SHIMMY_POSIX_H
#define SHIMMY_POSIX_H

#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

/** A program to start beside this one, with one descriptor of this process handed on. */
typedef struct {
    const char *program;
    char *const *argv;
    int from_fd; /* The descriptor here. */
    int as_fd;   /* Its number in the started program. */
} ShimmyPosixProgram;

/** Where a read at a place puts its bytes. */
typedef struct {
    void *out;
    size_t cap;
} ShimmyPosixRead;

/** The process and signal calls. */
typedef struct {
    int (*open_pipe)(int ends[2]);
    pid_t (*fork_child)(void);
    int (*close_on_exec)(int fd);
    /* Moves a descriptor to floor or above, closing on exec. */
    int (*lift_fd)(int fd, int floor);
    ssize_t (*read_fd)(int fd, void *out, size_t cap);
    ssize_t (*read_at)(int fd, ShimmyPosixRead into, uint64_t at);
    ssize_t (*write_fd)(int fd, const void *data, size_t len);
    int (*open_read)(const char *path);
    /* A new private file, or an emptied one. */
    int (*open_record)(const char *path);
    void (*close_fd)(int fd);
    pid_t (*wait_for)(pid_t pid);
    int (*change_dir)(const char *dir);
    /* Replaces this program. Returns only on failure. */
    void (*run_program)(const char *program, char *const argv[]);
    /* Ends this process at once. */
    void (*leave)(int code);
    /* Answers 0 or an errno. */
    int (*spawn)(const ShimmyPosixProgram *program, pid_t *pid);
    int (*set_action)(int sig, const struct sigaction *act, struct sigaction *old);
    int (*set_stack)(const stack_t *next, stack_t *old);
    int (*raise_signal)(int sig);
} ShimmyPosix;

/** Puts another table behind the calls. NULL puts the system back. Call it before a second thread runs. */
void shimmy_posix_use(const ShimmyPosix *table);

/** The table in use. */
const ShimmyPosix *shimmy_posix(void);

#endif
