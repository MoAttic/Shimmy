/* SPDX-License-Identifier: MIT */
/* Linux session for the shared crash report and uninstall dialog. It runs on the same backends as
 * the wizard: native Wayland first, X11 through libX11.so.6 only when Wayland fails. */

#include "shimmy/dialog.h"
#include "shimmy/linux_backend.h"
#include "shimmy/render.h"
#include "shimmy_linux_internal.h"
#include "shimmy_portal.h"
#include "shimmy_format.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <spawn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>


#define DIALOG_W SHIMMY_DEFAULT_WIDTH
#define DIALOG_H SHIMMY_DEFAULT_HEIGHT

typedef struct {
    ShimmyDialogModel *m;
    const ShimmyLinuxBackend *be;
    ShimmyLinuxWindow *win;
    ShimmyDialogHost host;
    ShimmyRenderContext *rctx;
    uint8_t *rgba;
    ShimmyDialogLayout layout;
    ShimmyDialogHit hovered;
    int scroll;
    int pipefd[2];
    pthread_mutex_t mu;
    pthread_t worker;
    bool worker_active;
    bool worker_done;
    bool running;
    bool dirty;
} DialogSession;

/* ---- open folders and links ---- */

static void *reap_child(void *arg)
{
    pid_t pid = (pid_t)(intptr_t)arg;
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    return NULL;
}

/* xdg-open may keep running while a browser starts, so a detached thread reaps it and the dialog
 * never waits on it. */
static bool spawn_xdg_open(const char *target, char *err, size_t err_cap)
{
    static char program[] = "xdg-open";
    char *address = strdup(target);
    if (!address) {
        shimmy_format_clip(err, err_cap, "xdg-open could not start: out of memory");
        return false;
    }
    char *argv[] = {program, address, NULL};
    posix_spawnattr_t attr;
    posix_spawnattr_init(&attr);
    posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSID);
    pid_t pid = 0;
    int rc = posix_spawnp(&pid, "xdg-open", NULL, &attr, argv, environ);
    posix_spawnattr_destroy(&attr);
    free(address);
    if (rc != 0) {
        shimmy_format_clip(err, err_cap, "xdg-open could not start: %s", strerror(rc));
        return false;
    }
    pthread_t t;
    pthread_attr_t ta;
    pthread_attr_init(&ta);
    pthread_attr_setdetachstate(&ta, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&t, &ta, reap_child, (void *)(intptr_t)pid) != 0) {
        int status = 0;
        waitpid(pid, &status, WNOHANG);
    }
    pthread_attr_destroy(&ta);
    return true;
}

static ShimmyLinuxOpenFn g_opener;

void shimmy_linux_set_opener(ShimmyLinuxOpenFn opener)
{
    g_opener = opener;
}

bool shimmy_linux_open(const char *parent_handle, const char *target, bool folder, char *err, size_t err_cap)
{
    if (g_opener) {
        return g_opener(parent_handle, target, folder, err, err_cap);
    }
    char cause[512];
    cause[0] = '\0';
    if (shimmy_portal_open(parent_handle, target, folder, cause, sizeof cause) == SHIMMY_PORTAL_CHOSEN) {
        return true;
    }
    if (spawn_xdg_open(target, err, err_cap)) {
        return true;
    }
    size_t used = strlen(err ? err : "");
    if (err && used + 2 < err_cap && cause[0]) {
        shimmy_format_clip(err + used, err_cap - used, ". %s", cause);
    }
    return false;
}

static bool host_copy(ShimmyDialogHost *host, const char *text)
{
    DialogSession *s = (DialogSession *)host->ctx;
    char err[256];
    err[0] = '\0';
    if (!s->be->set_clipboard) {
        (void)fprintf(stderr, "the %s backend has no clipboard\n", s->be->name);
        return false;
    }
    if (!s->be->set_clipboard(s->win, text, err, sizeof err)) {
        (void)fprintf(stderr, "clipboard: %s\n", err);
        return false;
    }
    return true;
}

static bool host_open(DialogSession *s, const char *target, bool folder)
{
    char parent[256];
    parent[0] = '\0';
    if (s->be->parent_handle && !s->be->parent_handle(s->win, parent, sizeof parent)) {
        parent[0] = '\0';
    }
    char err[768];
    err[0] = '\0';
    if (shimmy_linux_open(parent, target, folder, err, sizeof err)) {
        return true;
    }
    (void)fprintf(stderr, "%s\n", err);
    return false;
}

static bool host_open_folder(ShimmyDialogHost *host, const char *path)
{
    return host_open((DialogSession *)host->ctx, path, true);
}

static bool host_open_url(ShimmyDialogHost *host, const char *url)
{
    return host_open((DialogSession *)host->ctx, url, false);
}

/* ---- session ---- */

static void notify(DialogSession *s)
{
    uint8_t b = 1;
    if (s->pipefd[1] >= 0 && write(s->pipefd[1], &b, 1) < 0) {
        (void)errno;
    }
}

static void *worker_main(void *arg)
{
    DialogSession *s = (DialogSession *)arg;
    if (s->m->work) {
        s->m->work(s->m);
    }
    pthread_mutex_lock(&s->mu);
    s->worker_done = true;
    pthread_mutex_unlock(&s->mu);
    notify(s);
    return NULL;
}

static void press_button(DialogSession *s, int index)
{
    ShimmyDialogModel *m = s->m;
    if (m->busy || index < 0 || (size_t)index >= m->button_count || !m->buttons[index].enabled) {
        return;
    }
    ShimmyDialogAfter after = m->on_button ? m->on_button(m, m->buttons[index].id, &s->host) : SHIMMY_DIALOG_CLOSE;
    if (after == SHIMMY_DIALOG_CLOSE) {
        s->running = false;
    } else if (after == SHIMMY_DIALOG_RUN_WORK && m->work) {
        m->busy = true;
        s->worker_done = false;
        if (pthread_create(&s->worker, NULL, worker_main, s) == 0) {
            s->worker_active = true;
        } else {
            m->work(m);
            m->busy = false;
            if (m->work_done) {
                m->work_done(m);
            }
        }
    }
    s->dirty = true;
}

static int primary_index(const ShimmyDialogModel *m)
{
    for (size_t i = 0; i < m->button_count; ++i) {
        if (m->buttons[i].primary) {
            return (int)i;
        }
    }
    return -1;
}

static void scroll_body(DialogSession *s, int delta)
{
    int max = s->layout.body_total_lines - s->layout.body_visible_lines;
    if (max < 0) {
        max = 0;
    }
    int next = s->scroll + delta;
    next = next < 0 ? 0 : (next > max ? max : next);
    if (next != s->scroll) {
        s->scroll = next;
        s->dirty = true;
    }
}

static void on_event(void *userdata, const ShimmyLinuxEvent *ev)
{
    DialogSession *s = (DialogSession *)userdata;
    if (ev->type == SHIMMY_LEV_CLOSE) {
        if (!s->m->busy) {
            s->running = false;
        }
        return;
    }
    if (ev->type == SHIMMY_LEV_EXPOSE) {
        s->dirty = true;
        return;
    }
    if (!s->win) {
        return;
    }
    switch (ev->type) {
    case SHIMMY_LEV_POINTER_MOTION: {
        ShimmyDialogHit h = shimmy_dialog_hit_test(&s->layout, ev->x, ev->y);
        if (h.kind != s->hovered.kind || h.index != s->hovered.index) {
            bool was_badge = s->hovered.kind == SHIMMY_DIALOG_HIT_LINK;
            bool on_badge = h.kind == SHIMMY_DIALOG_HIT_LINK;
            if (was_badge != on_badge && s->be->set_pointer_hand) {
                s->be->set_pointer_hand(s->win, on_badge);
            }
            s->hovered = h;
            s->dirty = true;
        }
        break;
    }
    case SHIMMY_LEV_POINTER_BUTTON: {
        if (ev->button != SHIMMY_BUTTON_PRIMARY) {
            break;
        }
        ShimmyDialogHit h = shimmy_dialog_hit_test(&s->layout, ev->x, ev->y);
        if (h.kind == SHIMMY_DIALOG_HIT_BUTTON && h.enabled) {
            press_button(s, h.index);
        } else if (h.kind == SHIMMY_DIALOG_HIT_LINK && h.enabled) {
            shimmy_dialog_open_link(s->m, &s->host);
            s->dirty = true;
        } else if (h.kind == SHIMMY_DIALOG_HIT_CHOICE && h.enabled) {
            if (s->m->choice != h.index) {
                s->m->choice = h.index;
                s->scroll = 0;
                if (s->m->on_choice) {
                    s->m->on_choice(s->m);
                }
            }
            s->dirty = true;
        } else if (h.kind == 0 && s->be->begin_move) {
            s->be->begin_move(s->win);
        }
        break;
    }
    case SHIMMY_LEV_SCROLL:
        scroll_body(s, ev->scroll * 3);
        break;
    case SHIMMY_LEV_KEY:
        if (ev->key == SHIMMY_KEY_ESCAPE && !s->m->busy) {
            s->running = false;
        } else if (ev->key == SHIMMY_KEY_RETURN) {
            press_button(s, primary_index(s->m));
        } else if (ev->key == SHIMMY_KEY_UP) {
            scroll_body(s, -1);
        } else if (ev->key == SHIMMY_KEY_DOWN) {
            scroll_body(s, 1);
        }
        break;
    case SHIMMY_LEV_CLOSE:
    case SHIMMY_LEV_EXPOSE:
    case SHIMMY_LEV_TEXT:
    default:
        break;
    }
}

static void drain(DialogSession *s)
{
    uint8_t buf[32];
    while (read(s->pipefd[0], buf, sizeof buf) > 0) {
    }
    pthread_mutex_lock(&s->mu);
    bool done = s->worker_done;
    pthread_mutex_unlock(&s->mu);
    if (done && s->worker_active) {
        pthread_join(s->worker, NULL);
        s->worker_active = false;
        s->m->busy = false;
        if (s->m->work_done) {
            s->m->work_done(s->m);
        }
    }
    s->dirty = true;
}

static bool wait_and_dispatch(DialogSession *s)
{
    ShimmyLinuxWait w = s->be->prepare_wait(s->win);
    if (w == SHIMMY_WAIT_ERROR) {
        return false;
    }
    struct pollfd fds[2];
    fds[0].fd = s->be->wait_fd(s->win);
    fds[0].events = POLLIN;
    fds[0].revents = 0;
    fds[1].fd = s->pipefd[0];
    fds[1].events = POLLIN;
    fds[1].revents = 0;
    int rc = poll(fds, 2, (w == SHIMMY_WAIT_READY) ? 0 : -1);
    if (rc < 0 && errno != EINTR) {
        return false;
    }
    if (rc > 0 && ((unsigned)fds[1].revents & (unsigned)POLLIN)) {
        drain(s);
    }
    if (rc > 0 && ((unsigned)fds[0].revents & ((unsigned)POLLERR | (unsigned)POLLHUP)) &&
            !((unsigned)fds[0].revents & (unsigned)POLLIN)) {
        return false;
    }
    return s->be->dispatch(s->win);
}

static void session_free(DialogSession *s)
{
    if (s->worker_active) {
        pthread_join(s->worker, NULL);
    }
    pthread_mutex_destroy(&s->mu);
    if (s->pipefd[0] >= 0) {
        close(s->pipefd[0]);
    }
    if (s->pipefd[1] >= 0) {
        close(s->pipefd[1]);
    }
    if (s->rctx) {
        shimmy_render_destroy(s->rctx);
    }
    free(s->rgba);
    free(s);
}

int shimmy_linux_dialog_session_run(ShimmyDialogModel *m,
                                    const ShimmyLinuxBackend *backend,
                                    bool *opened,
                                    char *err,
                                    size_t err_cap)
{
    *opened = false;
    if (!m || !backend) {
        shimmy_format_clip(err, err_cap, "dialog: missing model or backend");
        return 1;
    }
    DialogSession *s = (DialogSession *)calloc(1, sizeof *s);
    if (!s) {
        shimmy_format_clip(err, err_cap, "dialog: out of memory");
        return 1;
    }
    s->m = m;
    s->be = backend;
    s->pipefd[0] = -1;
    s->pipefd[1] = -1;
    s->host.copy_text = host_copy;
    s->host.open_folder = host_open_folder;
    s->host.open_url = host_open_url;
    s->host.ctx = s;
    pthread_mutex_init(&s->mu, NULL);
    s->rgba = (uint8_t *)calloc((size_t)DIALOG_W * DIALOG_H * 4u, 1);
    if (!s->rgba || !shimmy_linux_notify_pipe(s->pipefd)) {
        shimmy_format_clip(err, err_cap, "dialog: cannot allocate frame or pipe");
        session_free(s);
        return 1;
    }
    s->rctx = shimmy_render_create(err, err_cap);
    if (!s->rctx) {
        session_free(s);
        return 1;
    }
    char app_id[160];
    shimmy_format_clip(app_id, sizeof app_id, "%s-dialog", (m->desc && m->desc->id && m->desc->id[0]) ? m->desc->id : "game");
    s->running = true;
    s->dirty = true;
    ShimmyLinuxWindowConfig cfg = {m->window_title[0] ? m->window_title : shimmy_display_title(m->desc), app_id, DIALOG_W, DIALOG_H,
                                   on_event, s};
    s->win = backend->open(&cfg, err, err_cap);
    if (!s->win) {
        session_free(s);
        return 1;
    }
    *opened = true;
    int rc = 0;
    while (s->running) {
        if (s->dirty) {
            s->dirty = false;
            if (!shimmy_render_dialog(s->rctx, m, &s->hovered, s->scroll, s->rgba, DIALOG_W, DIALOG_H, &s->layout) ||
                !backend->present(s->win, s->rgba, DIALOG_W, DIALOG_H)) {
                shimmy_format_clip(err, err_cap, "cannot present a frame");
                rc = 1;
                break;
            }
        }
        if (!wait_and_dispatch(s)) {
            shimmy_format_clip(err, err_cap, "display connection lost");
            rc = 1;
            break;
        }
    }
    if (s->worker_active) {
        pthread_join(s->worker, NULL);
        s->worker_active = false;
        m->busy = false;
        if (m->work_done) {
            m->work_done(m);
        }
    }
    backend->close(s->win);
    s->win = NULL;
    session_free(s);
    return rc;
}

static int run_dialog_session(void *ctx, const ShimmyLinuxBackend *be, bool *opened, char *err, size_t err_cap)
{
    return shimmy_linux_dialog_session_run((ShimmyDialogModel *)ctx, be, opened, err, err_cap);
}

int shimmy_linux_dialog_run_with(ShimmyDialogModel *m,
                                 const ShimmyLinuxBackendCandidate *candidates,
                                 size_t candidate_count,
                                 char *chosen,
                                 size_t chosen_cap,
                                 char *err,
                                 size_t err_cap)
{
    return shimmy_linux_run_candidates(candidates, candidate_count, run_dialog_session, m, chosen, chosen_cap, err,
                                       err_cap);
}

int shimmy_dialog_run(ShimmyDialogModel *m)
{
    ShimmyLinuxBackendCandidate cands[SHIMMY_LINUX_MAX_CANDIDATES];
    size_t n = shimmy_linux_default_candidates(cands, SHIMMY_LINUX_MAX_CANDIDATES);
    char err[2304];
    err[0] = '\0';
    int rc = shimmy_linux_dialog_run_with(m, cands, n, NULL, 0, err, sizeof err);
    if (rc != 0 && err[0]) {
        (void)fprintf(stderr, "%s\n", err);
    }
    return rc;
}
