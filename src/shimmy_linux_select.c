/* SPDX-License-Identifier: MIT */
/* Linux display backend selection. Native Wayland runs first. X11 is acquired, which opens
 * libX11.so.6 with dlopen, only after Wayland could not open a window. */

#include "shimmy/linux_backend.h"
#include "shimmy_linux_internal.h"
#include "shimmy_format.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

/** Buffer sizes for the causes of failed backends. */
enum { CAUSES_BYTES = 2048, CAUSE_BYTES = 1024, LINE_BYTES = 1100, RUN_CAUSE_BYTES = 2304 };

static const char k_named_cause[] = "%s: %s";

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

/** Tells whether the display connection failed with nothing left to read. */
static bool hung_up(short revents)
{
    bool failed = ((unsigned)revents & ((unsigned)POLLERR | (unsigned)POLLHUP)) != 0;
    bool readable = ((unsigned)revents & (unsigned)POLLIN) != 0;
    return failed && !readable;
}

bool shimmy_linux_wait_and_dispatch(const ShimmyLinuxWaiter *waiter)
{
    ShimmyLinuxWait wait = waiter->be->prepare_wait(waiter->win);
    if (wait == SHIMMY_WAIT_ERROR) {
        return false;
    }
    struct pollfd fds[2] = {
        {.fd = waiter->be->wait_fd(waiter->win), .events = POLLIN, .revents = 0},
        {.fd = waiter->notify_fd, .events = POLLIN, .revents = 0},
    };
    int ready = poll(fds, 2, wait == SHIMMY_WAIT_READY ? 0 : -1);
    if (ready < 0 && errno != EINTR) {
        return false;
    }
    if (ready > 0 && ((unsigned)fds[1].revents & (unsigned)POLLIN)) {
        waiter->notified(waiter->ctx);
    }
    if (ready > 0 && hung_up(fds[0].revents)) {
        return false;
    }
    return waiter->be->dispatch(waiter->win);
}

/** Appends one line to the collected causes. */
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

/** Answers the built in Wayland backend. */
static const ShimmyLinuxBackend *acquire_wayland(void *ctx, char *err, size_t err_cap)
{
    (void)ctx;
    (void)err;
    (void)err_cap;
    return shimmy_linux_wayland_backend();
}

/** Has nothing to release. */
static void release_wayland(void *ctx)
{
    (void)ctx;
}

/** Loads libX11 and answers its backend. */
static const ShimmyLinuxBackend *acquire_x11(void *ctx, char *err, size_t err_cap)
{
    (void)ctx;
    return shimmy_linux_x11_acquire(SHIMMY_LINUX_X11_SONAME, err, err_cap);
}

/** Closes the libX11 that was loaded. */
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

/** Adapts the wizard session to the candidate loop. */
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
    ShimmyLinuxCandidates set = {candidates, candidate_count};
    ShimmyLinuxOutcome out = {chosen, chosen_cap, err, err_cap};
    return shimmy_linux_run_candidates(&set, run_wizard_session, desc ? &copy : NULL, &out);
}

/** Adds why one backend did not serve. */
static void note_cause(char *causes, size_t cap, const char *name, const char *cause)
{
    char line[LINE_BYTES];
    shimmy_format_clip(line, sizeof line, k_named_cause, name, cause);
    append_err(causes, cap, line);
}

/** What the candidates are run with and what their causes are. */
typedef struct {
    ShimmyLinuxSessionFn run;
    void *ctx;
    char causes[CAUSES_BYTES];
    char cause[CAUSE_BYTES];
    int rc;
} Attempt;

/** Runs one candidate. True when its window opened, which ends the search. */
static bool try_candidate(const ShimmyLinuxBackendCandidate *c, Attempt *a)
{
    a->cause[0] = '\0';
    const ShimmyLinuxBackend *be = c->acquire(c->ctx, a->cause, sizeof a->cause);
    if (!be) {
        note_cause(a->causes, sizeof a->causes, c->name, a->cause[0] ? a->cause : "unavailable");
        return false;
    }
    bool opened = false;
    a->rc = a->run(a->ctx, be, &opened, a->cause, sizeof a->cause);
    c->release(c->ctx);
    if (!opened) {
        note_cause(a->causes, sizeof a->causes, c->name, a->cause[0] ? a->cause : "window did not open");
        return false;
    }
    return true;
}

/** Empties a text the caller may not have given. */
static void clear_text(char *text, size_t cap)
{
    if (text && cap) {
        text[0] = '\0';
    }
}

/** Says which backends were passed over before the one that runs. */
static void announce_fallback(const char *name, const char *causes)
{
    if (causes[0]) {
        (void)fprintf(stderr, "using the %s backend after:\n%s\n", name, causes);
    }
}

int shimmy_linux_run_candidates(const ShimmyLinuxCandidates *set,
                                ShimmyLinuxSessionFn run,
                                void *ctx,
                                const ShimmyLinuxOutcome *out)
{
    char *chosen = out->chosen;
    size_t chosen_cap = out->chosen_cap;
    char *err = out->err;
    size_t err_cap = out->err_cap;
    clear_text(chosen, chosen_cap);
    clear_text(err, err_cap);
    Attempt a;
    a.run = run;
    a.ctx = ctx;
    a.causes[0] = '\0';

    for (size_t i = 0; i < set->count; ++i) {
        const ShimmyLinuxBackendCandidate *c = &set->list[i];
        if (!try_candidate(c, &a)) {
            continue;
        }
        announce_fallback(c->name, a.causes);
        if (chosen && chosen_cap) {
            shimmy_format_clip(chosen, chosen_cap, "%s", c->name);
        }
        if (a.rc != 0 && err && err_cap) {
            shimmy_format_clip(err, err_cap, k_named_cause, c->name, a.cause);
        }
        return a.rc;
    }

    if (err && err_cap) {
        shimmy_format_clip(err, err_cap,
                           "no display backend could start.\n%s\n"
                           "Fix: run inside a Wayland session, or an X11 session with " SHIMMY_LINUX_X11_SONAME " installed.",
                           a.causes[0] ? a.causes : "no backend is configured");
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
    char err[RUN_CAUSE_BYTES];
    int rc = shimmy_linux_run_with(desc, cands, n, NULL, 0, err, sizeof err);
    if (rc != 0 && err[0]) {
        (void)fprintf(stderr, "%s\n", err);
    }
    return rc;
}
