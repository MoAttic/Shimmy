/* SPDX-License-Identifier: MIT */
/* Linux display backend selection. Native Wayland runs first. X11 is acquired, which opens
 * libX11.so.6 with dlopen, only after Wayland could not open a window. */

#include "shimmy/linux_backend.h"
#include "shimmy_linux_internal.h"
#include "shimmy_format.h"

#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

bool shimmy_linux_notify_pipe(int fds[2])
{
    if (pipe(fds) != 0) {
        fds[0] = fds[1] = -1;
        return false;
    }
    for (int i = 0; i < 2; ++i) {
        if (fcntl(fds[i], F_SETFL, O_NONBLOCK) != 0 || fcntl(fds[i], F_SETFD, FD_CLOEXEC) != 0) {
            return false;
        }
    }
    return true;
}

static void append_err(char *err, size_t err_cap, const char *line)
{
    if (!err || err_cap == 0) {
        return;
    }
    size_t used = strnlen(err, err_cap);
    if (used + 1 >= err_cap) {
        return;
    }
    shimmy_format_clip(err + used, err_cap - used, "%s%s", used ? "\n" : "", line);
}

static const ShimmyLinuxBackend *acquire_wayland(void *ctx, char *err, size_t err_cap)
{
    (void)ctx;
    (void)err;
    (void)err_cap;
    return shimmy_linux_wayland_backend();
}

static void release_wayland(void *ctx)
{
    (void)ctx;
}

static const ShimmyLinuxBackend *acquire_x11(void *ctx, char *err, size_t err_cap)
{
    (void)ctx;
    return shimmy_linux_x11_acquire(SHIMMY_LINUX_X11_SONAME, err, err_cap);
}

static void release_x11(void *ctx)
{
    (void)ctx;
    shimmy_linux_x11_release();
}

size_t shimmy_linux_default_candidates(ShimmyLinuxBackendCandidate *out, size_t out_cap)
{
    if (!out || out_cap < SHIMMY_LINUX_MAX_CANDIDATES) {
        return 0;
    }
    out[0].name = "wayland";
    out[0].acquire = acquire_wayland;
    out[0].release = release_wayland;
    out[0].ctx = NULL;
    out[1].name = "x11";
    out[1].acquire = acquire_x11;
    out[1].release = release_x11;
    out[1].ctx = NULL;
    return SHIMMY_LINUX_MAX_CANDIDATES;
}

static int run_wizard_session(void *ctx, const ShimmyLinuxBackend *be, bool *opened, char *err, size_t err_cap)
{
    return shimmy_linux_session_run((const ShimmyGameDescriptor *)ctx, be, opened, err, err_cap);
}

int shimmy_linux_run_with(const ShimmyGameDescriptor *desc,
                          const ShimmyLinuxBackendCandidate *candidates,
                          size_t candidate_count,
                          char *chosen,
                          size_t chosen_cap,
                          char *err,
                          size_t err_cap)
{
    /* The session reads its descriptor through a context that carries no const. */
    ShimmyGameDescriptor copy = {0};
    if (desc) {
        copy = *desc;
    }
    return shimmy_linux_run_candidates(candidates, candidate_count, run_wizard_session, desc ? &copy : NULL,
                                       chosen, chosen_cap, err, err_cap);
}

int shimmy_linux_run_candidates(const ShimmyLinuxBackendCandidate *candidates,
                                size_t candidate_count,
                                ShimmyLinuxSessionFn run,
                                void *ctx,
                                char *chosen,
                                size_t chosen_cap,
                                char *err,
                                size_t err_cap)
{
    if (chosen && chosen_cap) {
        chosen[0] = '\0';
    }
    if (err && err_cap) {
        err[0] = '\0';
    }
    char causes[2048];
    causes[0] = '\0';

    for (size_t i = 0; i < candidate_count; ++i) {
        const ShimmyLinuxBackendCandidate *c = &candidates[i];
        char cause[1024];
        char line[1100];
        cause[0] = '\0';
        const ShimmyLinuxBackend *be = c->acquire(c->ctx, cause, sizeof cause);
        if (!be) {
            shimmy_format_clip(line, sizeof line, "%s: %s", c->name, cause[0] ? cause : "unavailable");
            append_err(causes, sizeof causes, line);
            continue;
        }
        bool opened = false;
        int rc = run(ctx, be, &opened, cause, sizeof cause);
        c->release(c->ctx);
        if (!opened) {
            shimmy_format_clip(line, sizeof line, "%s: %s", c->name, cause[0] ? cause : "window did not open");
            append_err(causes, sizeof causes, line);
            continue;
        }
        if (causes[0]) {
            (void)fprintf(stderr, "using the %s backend after:\n%s\n", c->name, causes);
        }
        if (chosen && chosen_cap) {
            shimmy_format_clip(chosen, chosen_cap, "%s", c->name);
        }
        if (rc != 0 && err && err_cap) {
            shimmy_format_clip(err, err_cap, "%s: %s", c->name, cause);
        }
        return rc;
    }

    if (err && err_cap) {
        shimmy_format_clip(err, err_cap,
                           "no display backend could start.\n%s\n"
                           "Fix: run inside a Wayland session, or an X11 session with " SHIMMY_LINUX_X11_SONAME " installed.",
                           causes[0] ? causes : "no backend is configured");
    }
    return 1;
}

int shimmy_run_gui(const ShimmyGameDescriptor *desc)
{
    if (!desc) {
        return 1;
    }
    ShimmyLinuxBackendCandidate cands[SHIMMY_LINUX_MAX_CANDIDATES];
    size_t n = shimmy_linux_default_candidates(cands, SHIMMY_LINUX_MAX_CANDIDATES);
    char err[2304];
    int rc = shimmy_linux_run_with(desc, cands, n, NULL, 0, err, sizeof err);
    if (rc != 0 && err[0]) {
        (void)fprintf(stderr, "%s\n", err);
    }
    return rc;
}
