/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_LINUX_INTERNAL_H
#define SHIMMY_LINUX_INTERNAL_H

#include "shimmy/dialog.h"
#include "shimmy/linux_backend.h"

#include <stdbool.h>
#include <stddef.h>

/* Runs one session on an acquired backend. Sets *opened when a window opened. */
typedef int (*ShimmyLinuxSessionFn)(void *ctx, const ShimmyLinuxBackend *be, bool *opened, char *err, size_t err_cap);

/* Tries each candidate in order until one opens a window, then answers that session's exit code.
 * Answers 1 with every cause in err when none could open. */
int shimmy_linux_run_candidates(const ShimmyLinuxBackendCandidate *candidates,
                                size_t candidate_count,
                                ShimmyLinuxSessionFn run,
                                void *ctx,
                                char *chosen,
                                size_t chosen_cap,
                                char *err,
                                size_t err_cap);

/* Runs the shared dialog on one acquired backend. */
int shimmy_linux_dialog_session_run(ShimmyDialogModel *m,
                                    const ShimmyLinuxBackend *backend,
                                    bool *opened,
                                    char *err,
                                    size_t err_cap);

/* Runs the shared dialog on the first candidate that opens. */
int shimmy_linux_dialog_run_with(ShimmyDialogModel *m,
                                 const ShimmyLinuxBackendCandidate *candidates,
                                 size_t candidate_count,
                                 char *chosen,
                                 size_t chosen_cap,
                                 char *err,
                                 size_t err_cap);

/* Opens a folder or a web link through the desktop portal, then xdg-open. */
bool shimmy_linux_open(const char *parent_handle, const char *target, bool folder, char *err, size_t err_cap);

/* The seam behind shimmy_linux_open. Tests install a fake so no browser starts. NULL restores the
 * portal and xdg-open path. */
typedef bool (*ShimmyLinuxOpenFn)(const char *parent_handle, const char *target, bool folder, char *err, size_t err_cap);
void shimmy_linux_set_opener(ShimmyLinuxOpenFn opener);

#endif
