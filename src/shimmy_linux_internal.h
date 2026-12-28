/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_LINUX_INTERNAL_H
#define SHIMMY_LINUX_INTERNAL_H

#include "shimmy/dialog.h"
#include "shimmy/linux_backend.h"

#include <stdbool.h>
#include <stddef.h>

/* The X11 library the X11 backend opens with dlopen. */
#define SHIMMY_LINUX_X11_SONAME "libX11.so.6"

/** Opens soname with dlopen and resolves every Xlib call the X11 backend makes. Answers the X11
 * backend, or NULL with the cause in err when the library or a symbol is missing. The default
 * selection passes SHIMMY_LINUX_X11_SONAME, and tests pass a missing name. */
const ShimmyLinuxBackend *shimmy_linux_x11_acquire(const char *soname, char *err, size_t err_cap);

/** Closes the library shimmy_linux_x11_acquire opened. Safe to call when nothing is open. */
void shimmy_linux_x11_release(void);

/* Runs one session on an acquired backend. Sets *opened when a window opened. */
typedef int (*ShimmyLinuxSessionFn)(void *ctx, const ShimmyLinuxBackend *be, bool *opened, char *err, size_t err_cap);

/** The backends to try, first one first. */
typedef struct {
    const ShimmyLinuxBackendCandidate *list;
    size_t count;
} ShimmyLinuxCandidates;

/** Where a run says which backend ran and why none did. Either text may be NULL. */
typedef struct {
    char *chosen;
    size_t chosen_cap;
    char *err;
    size_t err_cap;
} ShimmyLinuxOutcome;

/** Tries each candidate in order until one opens a window, then answers that session's exit code.
 * Answers 1 with every cause in err when none could open. */
int shimmy_linux_run_candidates(const ShimmyLinuxCandidates *set,
                                ShimmyLinuxSessionFn run,
                                void *ctx,
                                const ShimmyLinuxOutcome *out);

/* Runs the shared dialog on one acquired backend. */
int shimmy_linux_dialog_session_run(ShimmyDialogModel *m,
                                    const ShimmyLinuxBackend *backend,
                                    bool *opened,
                                    char *err,
                                    size_t err_cap);

/* Runs the shared dialog on the first candidate that opens. */
int shimmy_linux_dialog_run_with(ShimmyDialogModel *m,
                                 const ShimmyLinuxCandidates *set,
                                 const ShimmyLinuxOutcome *out);

/* Opens a folder or a web link through the desktop portal, then xdg-open. */
bool shimmy_linux_open(const char *parent_handle, const char *target, bool folder, char *err, size_t err_cap);

/* The seam behind shimmy_linux_open. Tests install a fake so no browser starts. NULL restores the
 * portal and xdg-open path. */
typedef bool (*ShimmyLinuxOpenFn)(const char *parent_handle, const char *target, bool folder, char *err, size_t err_cap);
void shimmy_linux_set_opener(ShimmyLinuxOpenFn opener);

/** Writes text to the pipe of another client and closes nothing. A reader that went away never raises
 * SIGPIPE here and a reader that stalls costs at most timeout_ms. Answers whether all of it went out. */
bool shimmy_linux_write_pipe(int fd, const char *text, size_t size, int timeout_ms);

/** Opens a pipe whose ends never block and close on exec, the way a window loop is woken. */
bool shimmy_linux_notify_pipe(int fds[2]);

/** What one blocking wait of a window loop reads: the backend, its window and the notification pipe. */
typedef struct {
    const ShimmyLinuxBackend *be;
    ShimmyLinuxWindow *win;
    int notify_fd;
    void (*notified)(void *ctx); /* Empties the pipe and takes what the threads reported. */
    void *ctx;
} ShimmyLinuxWaiter;

/** Blocks on the backend and the pipe, then delivers what arrived. Answers false when the display is
 * lost. */
bool shimmy_linux_wait_and_dispatch(const ShimmyLinuxWaiter *waiter);

#endif
