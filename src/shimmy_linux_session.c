/* SPDX-License-Identifier: MIT */
/* Display independent Linux wizard session. A ShimmyLinuxBackend delivers input events
 * and shows frames. This file owns wizard state, the install worker thread, the portal
 * picker thread and the in-app picker overlay used when no portal answers. */

#include "shimmy/desktop.h"
#include "shimmy/linux_backend.h"
#include "shimmy/render.h"
#include "shimmy/shimmy.h"
#include "shimmy/wizard.h"
#include "shimmy_fs.h"
#include "shimmy_linux_internal.h"
#include "shimmy_portal.h"
#include "shimmy_wizard_internal.h"
#include "shimmy_format.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define PICKER_MAX_ENTRIES 512
#define PICKER_ROW_H 26

typedef struct {
    char name[256];
} PickerEntry;

/* The built in folder picker. */
typedef struct {
    bool open;
    char current_dir[SHIMMY_PATH_MAX];
    PickerEntry entries[PICKER_MAX_ENTRIES];
    int entry_count;
    int selected;
    int scroll;
    const char *note; /* Why the list is not the whole folder, or NULL. */
} OverlayPicker;

/* The worker runs on its own copy of the wizard state. Each progress step puts a copy into shown under
 * the session lock, and the window takes it from there, so no thread reads what the other writes. */
typedef struct {
    ShimmyWizardState state;
    ShimmyWizardState shown;
    bool has_shown;
    bool done;
} InstallWorker;

typedef struct {
    char parent[256];
    char start_dir[SHIMMY_PATH_MAX];
    ShimmyPortalResult result;
    char path[SHIMMY_PATH_MAX];
    char err[512];
    bool done;
} PortalJob;

typedef struct {
    const ShimmyGameDescriptor *desc;
    const ShimmyLinuxBackend *be;
    ShimmyLinuxWindow *win;
    ShimmyWizardState state;
    ShimmyRenderContext *rctx;
    ShimmyRenderOptions ropts;
    ShimmyRenderLayout layout;
    uint8_t *rgba;
    int width;
    int height;

    OverlayPicker picker;
    ShimmyRect pk_list;
    ShimmyRect pk_cancel;
    ShimmyRect pk_select;

    pthread_mutex_t mu;
    int pipefd[2];
    InstallWorker worker;
    pthread_t worker_thread;
    bool worker_active;
    PortalJob portal;
    pthread_t portal_thread;
    bool portal_active;

    bool running;
    bool dirty;
    bool launch_after_close;
} Session;

static const char k_folder_title[] = "Choose Install Folder";

static int cmp_picker_entries(const void *a, const void *b)
{
    const PickerEntry *ea = (const PickerEntry *)a;
    const PickerEntry *eb = (const PickerEntry *)b;
    if (strcmp(ea->name, "..") == 0) {
        return -1;
    }
    if (strcmp(eb->name, "..") == 0) {
        return 1;
    }
    return strcmp(ea->name, eb->name);
}

/* Takes the folders that are not hidden, and links to folders. */
static bool picker_add_entry(const char *name, bool is_dir, void *userdata)
{
    OverlayPicker *pk = (OverlayPicker *)userdata;
    char full[SHIMMY_PATH_MAX];
    if (name[0] == '.' || !shimmy_fs_join(full, sizeof full, pk->current_dir, name) ||
        (!is_dir && !shimmy_fs_is_dir(full))) {
        return true;
    }
    if (pk->entry_count == PICKER_MAX_ENTRIES) {
        pk->note = "This folder holds more than fits here. Type the path instead.";
        return false;
    }
    if (!shimmy_format(pk->entries[pk->entry_count].name, sizeof pk->entries[0].name, "%s", name)) {
        pk->note = "A name too long to show is left out. Type the path instead.";
        return true;
    }
    pk->entry_count++;
    return true;
}

static void picker_load_dir(OverlayPicker *pk, const char *dir_path)
{
    if (!dir_path || !dir_path[0]) {
        dir_path = "/";
    }
    if (!shimmy_fs_copy_path(pk->current_dir, sizeof pk->current_dir, dir_path)) {
        shimmy_format_clip(pk->current_dir, sizeof pk->current_dir, "/");
    }
    pk->entry_count = 0;
    pk->selected = -1;
    pk->scroll = 0;
    pk->note = NULL;

    if (strcmp(pk->current_dir, "/") != 0) {
        shimmy_format_clip(pk->entries[pk->entry_count].name, sizeof pk->entries[0].name, "..");
        pk->entry_count++;
    }
    if (!shimmy_fs_is_dir(pk->current_dir) || !shimmy_fs_list(pk->current_dir, picker_add_entry, pk)) {
        pk->note = "This folder cannot be read.";
    }

    if (pk->entry_count > 1) {
        qsort(pk->entries, (size_t)pk->entry_count, sizeof(PickerEntry), cmp_picker_entries);
    }
}

static void picker_navigate_parent(OverlayPicker *pk)
{
    if (strcmp(pk->current_dir, "/") == 0) {
        return;
    }
    char next[SHIMMY_PATH_MAX];
    if (!shimmy_format(next, sizeof next, "%s", pk->current_dir)) {
        return;
    }
    char *slash = strrchr(next, '/');
    if (!slash || slash == next) {
        shimmy_format_clip(next, sizeof next, "/");
    } else {
        *slash = '\0';
    }
    picker_load_dir(pk, next);
}

/* Answers the directory to start browsing from: start_path itself, its parent, or HOME. */
static void picker_start_dir(const char *start_path, char *dir, size_t cap)
{
    dir[0] = '\0';
    if (start_path && start_path[0]) {
        if (shimmy_format(dir, cap, "%s", start_path) && !shimmy_fs_is_dir(dir)) {
            char *slash = strrchr(dir, '/');
            if (slash && slash != dir) {
                *slash = '\0';
                if (!shimmy_fs_is_dir(dir)) {
                    dir[0] = '\0';
                }
            } else {
                dir[0] = '\0';
            }
        }
    }
    if (!dir[0]) {
        const char *home = getenv("HOME");
        if (!shimmy_format(dir, cap, "%s", (home && home[0]) ? home : "/")) {
            shimmy_format_clip(dir, cap, "/");
        }
    }
}

static void picker_open(OverlayPicker *pk, const char *start_path)
{
    memset(pk, 0, sizeof *pk);
    pk->open = true;
    char dir[SHIMMY_PATH_MAX];
    picker_start_dir(start_path, dir, sizeof dir);
    picker_load_dir(pk, dir);
}

static void picker_render_overlay(ShimmyRenderContext *ctx,
                                  const OverlayPicker *pk,
                                  uint32_t accent,
                                  uint8_t *rgba,
                                  int w,
                                  int h,
                                  ShimmyRect *list_rect_out,
                                  ShimmyRect *btn_cancel_out,
                                  ShimmyRect *btn_select_out)
{
    ShimmyRect scrim = {0, 0, w, h};
    shimmy_draw_fill_rect(rgba, w, h, scrim, 0xA0000000u);

    int mw = w > 560 ? (int)((unsigned)w - 140u) : 420;
    int mh = h > 420 ? (int)((unsigned)h - 100u) : 320;
    int mx = (w - mw) / 2;
    int my = (h - mh) / 2;

    ShimmyRect modal = {mx, my, mw, mh};
    shimmy_draw_rounded_rect(rgba, w, h, modal, 10, 0xFFF8FAFCu);
    shimmy_draw_stroke_rect(rgba, w, h, modal, 0xFF94A3B8u);

    shimmy_draw_text(ctx, rgba, w, h, mx + 20, my + 16, 18, 0x0F172Au, k_folder_title, mw - 40);
    shimmy_draw_text(ctx, rgba, w, h, mx + 20, my + 44, 12, 0x475569u, pk->current_dir, mw - 40);

    ShimmyRect list_r = {mx + 20, my + 68, mw - 40, mh - 134};
    shimmy_draw_rounded_rect(rgba, w, h, list_r, 6, 0xFFFFFFFFu);
    shimmy_draw_stroke_rect(rgba, w, h, list_r, 0xFFCBD5E1u);

    /* The list is at least 186 pixels high, since the window holds mh at 320 or more. */
    unsigned visible = (unsigned)list_r.h / (unsigned)PICKER_ROW_H;
    for (unsigned row_at = 0; row_at < visible; ++row_at) {
        int i = (int)row_at;
        int idx = (int)((unsigned)pk->scroll + row_at);
        if (idx >= pk->entry_count) {
            break;
        }
        ShimmyRect row = {list_r.x + 2, list_r.y + 2 + i * PICKER_ROW_H, list_r.w - 4, PICKER_ROW_H};
        bool sel = (idx == pk->selected);
        if (sel) {
            shimmy_draw_fill_rect(rgba, w, h, row, 0xFF000000u | accent);
        } else if (i % 2 == 1) {
            shimmy_draw_fill_rect(rgba, w, h, row, 0xFFF8FAFCu);
        }

        shimmy_draw_text(ctx, rgba, w, h, row.x + 10, row.y + 6, 13, sel ? 0xFFFFFFu : 0x0F172Au,
                         pk->entries[idx].name, row.w - 20);
    }

    if (pk->note) {
        shimmy_draw_text(ctx, rgba, w, h, mx + 20, my + mh - 40, 12, 0x991B1Bu, pk->note, mw - 264);
    }

    ShimmyRect btn_cancel = {mx + mw - 224, my + mh - 50, 96, 34};
    ShimmyRect btn_select = {mx + mw - 116, my + mh - 50, 96, 34};
    shimmy_draw_rounded_rect(rgba, w, h, btn_cancel, 6, 0xFFFFFFFFu);
    shimmy_draw_stroke_rect(rgba, w, h, btn_cancel, 0xFFCBD5E1u);
    shimmy_draw_text(ctx, rgba, w, h, btn_cancel.x + 24, btn_cancel.y + 10, 14, 0x334155u, "Cancel", 60);

    shimmy_draw_rounded_rect(rgba, w, h, btn_select, 6, 0xFF000000u | accent);
    shimmy_draw_text(ctx, rgba, w, h, btn_select.x + 24, btn_select.y + 10, 14, 0xFFFFFFu, "Select", 60);

    *list_rect_out = list_r;
    *btn_cancel_out = btn_cancel;
    *btn_select_out = btn_select;
}

static bool point_in_rect(ShimmyRect r, int x, int y)
{
    return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

/* Opens the selected folder in the list. */
static void picker_enter(OverlayPicker *pk)
{
    char next[SHIMMY_PATH_MAX];
    if (pk->selected < 0 || pk->selected >= pk->entry_count) {
        return;
    }
    const char *name = pk->entries[pk->selected].name;
    if (strcmp(name, "..") == 0) {
        picker_navigate_parent(pk);
    } else if (shimmy_fs_join(next, sizeof next, pk->current_dir, name)) {
        picker_load_dir(pk, next);
    }
}

/* Takes the selected folder, or the open one when none is selected. */
static void picker_choose(OverlayPicker *pk, ShimmyWizardState *state)
{
    char chosen[SHIMMY_PATH_MAX];
    if (pk->selected >= 0 && pk->selected < pk->entry_count &&
        strcmp(pk->entries[pk->selected].name, "..") != 0) {
        if (!shimmy_fs_join(chosen, sizeof chosen, pk->current_dir, pk->entries[pk->selected].name)) {
            return;
        }
    } else if (!shimmy_format(chosen, sizeof chosen, "%s", pk->current_dir)) {
        return;
    }
    shimmy_wizard_set_destination(state, chosen);
    pk->open = false;
}

static void notify_main(Session *s, uint8_t byte)
{
    if (s->pipefd[1] >= 0 && write(s->pipefd[1], &byte, 1) < 0) {
        (void)errno;
    }
}

/* Runs on the worker thread after each progress step. */
static void worker_progress_cb(int percent, const char *stage, void *userdata)
{
    (void)percent;
    (void)stage;
    Session *s = (Session *)userdata;
    pthread_mutex_lock(&s->mu);
    s->worker.shown = s->worker.state;
    s->worker.has_shown = true;
    pthread_mutex_unlock(&s->mu);
    notify_main(s, 1);
}

static void *worker_thread_main(void *arg)
{
    Session *s = (Session *)arg;
    shimmy_wizard_execute_install(&s->worker.state, worker_progress_cb, s);
    pthread_mutex_lock(&s->mu);
    s->worker.done = true;
    pthread_mutex_unlock(&s->mu);
    notify_main(s, 2);
    return NULL;
}

/* Starts the install on a thread. Without a thread it runs in place. */
static void start_worker(Session *s)
{
    if (s->worker_active) {
        return;
    }
    s->worker.state = s->state;
    s->worker.has_shown = false;
    s->worker.done = false;
    if (pthread_create(&s->worker_thread, NULL, worker_thread_main, s) == 0) {
        s->worker_active = true;
    } else {
        shimmy_wizard_execute_install(&s->state, NULL, NULL);
    }
    s->dirty = true;
}

static void *portal_thread_main(void *arg)
{
    Session *s = (Session *)arg;
    PortalJob *job = &s->portal;
    ShimmyPortalRequest req = {job->parent, k_folder_title, job->start_dir};
    char path[SHIMMY_PATH_MAX];
    char err[512];
    path[0] = '\0';
    err[0] = '\0';
    ShimmyPortalResult r = shimmy_portal_pick(&req, path, sizeof path, err, sizeof err);
    pthread_mutex_lock(&s->mu);
    job->result = r;
    if (!shimmy_format(job->path, sizeof job->path, "%s", path)) {
        job->result = SHIMMY_PORTAL_UNAVAILABLE;
    }
    shimmy_format_clip(job->err, sizeof job->err, "%s", err);
    job->done = true;
    pthread_mutex_unlock(&s->mu);
    notify_main(s, 3);
    return NULL;
}

/* Opens the desktop portal chooser on a thread. The in-app overlay opens when the
 * thread cannot start or the portal answers UNAVAILABLE. */
static void browse(Session *s)
{
    if (s->portal_active) {
        return;
    }
    PortalJob *job = &s->portal;
    memset(job, 0, sizeof *job);
    if (!s->be->parent_handle || !s->be->parent_handle(s->win, job->parent, sizeof job->parent)) {
        job->parent[0] = '\0';
    }
    picker_start_dir(s->state.install_dir, job->start_dir, sizeof job->start_dir);
    if (pthread_create(&s->portal_thread, NULL, portal_thread_main, s) == 0) {
        s->portal_active = true;
        return;
    }
    picker_open(&s->picker, s->state.install_dir);
    s->dirty = true;
}

static void portal_finish(Session *s)
{
    pthread_join(s->portal_thread, NULL);
    s->portal_active = false;
    PortalJob *job = &s->portal;
    if (job->result == SHIMMY_PORTAL_CHOSEN) {
        shimmy_wizard_set_destination(&s->state, job->path);
    } else if (job->result == SHIMMY_PORTAL_UNAVAILABLE) {
        (void)fprintf(stderr, "%s. Using the built in folder picker.\n", job->err);
        picker_open(&s->picker, s->state.install_dir);
    }
    s->dirty = true;
}

/* Waits for the worker and takes its final state. */
static void worker_finish(Session *s)
{
    pthread_join(s->worker_thread, NULL);
    s->worker_active = false;
    s->worker.has_shown = false;
    shimmy_wizard_publish(&s->state, &s->worker.state);
}

static void drain_notifications(Session *s)
{
    uint8_t drain[32];
    while (read(s->pipefd[0], drain, sizeof drain) > 0) {
    }
    bool worker_done = false;
    bool portal_done = false;
    pthread_mutex_lock(&s->mu);
    worker_done = s->worker.done;
    portal_done = s->portal.done;
    if (s->worker_active && s->worker.has_shown) {
        shimmy_wizard_publish(&s->state, &s->worker.shown);
        s->worker.has_shown = false;
    }
    pthread_mutex_unlock(&s->mu);
    if (worker_done && s->worker_active) {
        worker_finish(s);
    }
    if (portal_done && s->portal_active) {
        portal_finish(s);
    }
    s->dirty = true;
}

static void finish_or_advance(Session *s)
{
    if (s->worker_active) {
        return;
    }
    if (s->state.step == SHIMMY_STEP_COMPLETE) {
        if (s->state.install_succeeded && s->state.launch_on_finish) {
            s->launch_after_close = true;
        }
        s->running = false;
    } else if (shimmy_wizard_go_next(&s->state)) {
        if (s->state.step == SHIMMY_STEP_INSTALL) {
            start_worker(s);
        }
        s->dirty = true;
    }
}

/* Removes the last UTF-8 character from a NUL-terminated string. */
static void erase_last_utf8(char *s)
{
    size_t n = strlen(s);
    while (n > 0) {
        n--;
        unsigned char c = (unsigned char)s[n];
        if ((c & 0xC0u) != 0x80u) {
            break;
        }
    }
    s[n] = '\0';
}

static void field_edited(Session *s)
{
    shimmy_wizard_refresh_version(&s->state);
    s->dirty = true;
}

static void on_picker_event(Session *s, const ShimmyLinuxEvent *ev)
{
    OverlayPicker *pk = &s->picker;
    if (ev->type == SHIMMY_LEV_SCROLL) {
        if (ev->scroll < 0 && pk->scroll > 0) {
            pk->scroll--;
        } else if (ev->scroll > 0 && (unsigned)pk->scroll + 1u < (unsigned)pk->entry_count) {
            pk->scroll++;
        }
        s->dirty = true;
    } else if (ev->type == SHIMMY_LEV_POINTER_BUTTON && ev->button == SHIMMY_BUTTON_PRIMARY) {
        if (point_in_rect(s->pk_cancel, ev->x, ev->y)) {
            pk->open = false;
        } else if (point_in_rect(s->pk_select, ev->x, ev->y)) {
            picker_choose(pk, &s->state);
        } else if (point_in_rect(s->pk_list, ev->x, ev->y)) {
            int idx = pk->scroll + (ev->y - s->pk_list.y - 2) / PICKER_ROW_H;
            if (idx >= 0 && idx < pk->entry_count) {
                if (pk->selected == idx) {
                    picker_enter(pk);
                } else {
                    pk->selected = idx;
                }
            }
        }
        s->dirty = true;
    } else if (ev->type == SHIMMY_LEV_KEY) {
        if (ev->key == SHIMMY_KEY_ESCAPE) {
            pk->open = false;
        } else if (ev->key == SHIMMY_KEY_UP && pk->selected > 0) {
            pk->selected--;
            if (pk->selected < pk->scroll) {
                pk->scroll = pk->selected;
            }
        } else if (ev->key == SHIMMY_KEY_DOWN && (unsigned)pk->selected + 1u < (unsigned)pk->entry_count) {
            pk->selected++;
            int visible = s->pk_list.h / PICKER_ROW_H;
            if (visible > 0 && pk->selected >= pk->scroll + visible) {
                pk->scroll = pk->selected - visible + 1;
            }
        } else if (ev->key == SHIMMY_KEY_RETURN) {
            picker_choose(pk, &s->state);
        }
        s->dirty = true;
    }
}

/* Opens a web link in the system browser through the portal, then xdg-open. */
static bool session_open_url(const char *url, void *ctx)
{
    Session *s = (Session *)ctx;
    char parent[256];
    parent[0] = '\0';
    if (s->be->parent_handle && !s->be->parent_handle(s->win, parent, sizeof parent)) {
        parent[0] = '\0';
    }
    char err[768];
    err[0] = '\0';
    if (shimmy_linux_open(parent, url, false, err, sizeof err)) {
        return true;
    }
    (void)fprintf(stderr, "cannot open %s: %s\n", url, err);
    return false;
}

static void on_click(Session *s, int x, int y)
{
    ShimmyControlId cid = shimmy_render_hit_test(&s->layout, x, y);
    switch (cid) {
    case SHIMMY_CTRL_DIR_FIELD:
        s->ropts.focused = cid;
        break;
    case SHIMMY_CTRL_BROWSE_DIR:
        browse(s);
        break;
    case SHIMMY_CTRL_TOGGLE_PORTABLE:
        s->state.portable_mode = !s->state.portable_mode;
        break;
    case SHIMMY_CTRL_TOGGLE_DESKTOP:
        s->state.create_desktop_shortcut = !s->state.create_desktop_shortcut;
        break;
    case SHIMMY_CTRL_TOGGLE_MENU:
        s->state.create_menu_shortcut = !s->state.create_menu_shortcut;
        break;
    case SHIMMY_CTRL_TOGGLE_LAUNCH:
        s->state.launch_on_finish = !s->state.launch_on_finish;
        break;
    case SHIMMY_CTRL_SUPPORT_LINK:
        shimmy_wizard_open_support_link(&s->state, session_open_url, s);
        break;
    case SHIMMY_CTRL_CANCEL:
        if (!s->worker_active) {
            s->running = false;
        }
        break;
    case SHIMMY_CTRL_BACK:
        if (!s->worker_active) {
            shimmy_wizard_go_back(&s->state);
        }
        break;
    case SHIMMY_CTRL_NEXT:
        finish_or_advance(s);
        break;
    case SHIMMY_CTRL_NONE:
        s->ropts.focused = SHIMMY_CTRL_NONE;
        if (s->be->begin_move) {
            s->be->begin_move(s->win);
        }
        break;
    }
    s->dirty = true;
}

static void on_key(Session *s, ShimmyLinuxKey key)
{
    bool in_field = s->ropts.focused == SHIMMY_CTRL_DIR_FIELD;
    if (key == SHIMMY_KEY_ESCAPE) {
        if (!s->worker_active) {
            s->running = false;
        }
    } else if (key == SHIMMY_KEY_RETURN) {
        if (in_field) {
            shimmy_wizard_set_destination(&s->state, s->state.install_dir);
            s->dirty = true;
        } else {
            finish_or_advance(s);
        }
    } else if (key == SHIMMY_KEY_BACKSPACE && in_field && s->state.install_dir[0]) {
        erase_last_utf8(s->state.install_dir);
        field_edited(s);
    } else if (key == SHIMMY_KEY_TAB && s->state.step == SHIMMY_STEP_OPTIONS) {
        s->ropts.focused = SHIMMY_CTRL_DIR_FIELD;
        s->dirty = true;
    }
}

static void on_text(Session *s, const char *text)
{
    char *field = s->state.install_dir;
    size_t add = strnlen(text, sizeof ((ShimmyLinuxEvent *)0)->text);
    if (s->ropts.focused != SHIMMY_CTRL_DIR_FIELD || add == 0 || (unsigned char)text[0] < 0x20u || text[0] == 0x7F) {
        return;
    }
    size_t cur = strlen(field);
    if (cur + add + 1 > sizeof s->state.install_dir) {
        return;
    }
    memcpy(field + cur, text, add);
    field[cur + add] = '\0';
    field_edited(s);
}

static void on_event(void *userdata, const ShimmyLinuxEvent *ev)
{
    Session *s = (Session *)userdata;
    if (ev->type == SHIMMY_LEV_CLOSE) {
        if (!s->worker_active && !s->portal_active) {
            s->running = false;
        }
        return;
    }
    if (ev->type == SHIMMY_LEV_EXPOSE) {
        s->dirty = true;
        return;
    }
    /* Input that arrives while the backend is still opening has no window to act on. */
    if (!s->win || s->portal_active) {
        return;
    }
    if (s->picker.open) {
        on_picker_event(s, ev);
        return;
    }
    switch (ev->type) {
    case SHIMMY_LEV_POINTER_MOTION: {
        ShimmyControlId h = shimmy_render_hit_test(&s->layout, ev->x, ev->y);
        if (h != s->ropts.hovered) {
            bool was_badge = s->ropts.hovered == SHIMMY_CTRL_SUPPORT_LINK;
            bool on_badge = h == SHIMMY_CTRL_SUPPORT_LINK;
            if (was_badge != on_badge && s->be->set_pointer_hand) {
                s->be->set_pointer_hand(s->win, on_badge);
            }
            s->ropts.hovered = h;
            s->dirty = true;
        }
        break;
    }
    case SHIMMY_LEV_POINTER_BUTTON:
        if (ev->button == SHIMMY_BUTTON_PRIMARY) {
            on_click(s, ev->x, ev->y);
        }
        break;
    case SHIMMY_LEV_KEY:
        on_key(s, ev->key);
        break;
    case SHIMMY_LEV_TEXT:
        on_text(s, ev->text);
        break;
    case SHIMMY_LEV_CLOSE:
    case SHIMMY_LEV_EXPOSE:
    case SHIMMY_LEV_SCROLL:
    default:
        break;
    }
}

static bool render_and_present(Session *s)
{
    if (!shimmy_render_wizard(s->rctx, &s->state, &s->ropts, s->rgba, s->width, s->height, &s->layout)) {
        return false;
    }
    if (s->picker.open) {
        uint32_t accent = s->desc->accent_rgb ? (s->desc->accent_rgb & 0xFFFFFFu) : 0x2563EBu;
        picker_render_overlay(s->rctx, &s->picker, accent, s->rgba, s->width, s->height, &s->pk_list,
                              &s->pk_cancel, &s->pk_select);
    }
    s->dirty = false;
    return s->be->present(s->win, s->rgba, s->width, s->height);
}

/* Blocks on the backend fd and the notification pipe. Answers false when the display is lost. */
static bool wait_and_dispatch(Session *s)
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
        drain_notifications(s);
    }
    if (rc > 0 && ((unsigned)fds[0].revents & ((unsigned)POLLERR | (unsigned)POLLHUP)) &&
            !((unsigned)fds[0].revents & (unsigned)POLLIN)) {
        return false;
    }
    return s->be->dispatch(s->win);
}

static void session_free(Session *s)
{
    if (s->worker_active) {
        pthread_join(s->worker_thread, NULL);
    }
    if (s->portal_active) {
        pthread_join(s->portal_thread, NULL);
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

int shimmy_linux_session_run(const ShimmyGameDescriptor *desc,
                             const ShimmyLinuxBackend *backend,
                             bool *opened,
                             char *err,
                             size_t err_cap)
{
    *opened = false;
    if (!desc || !backend) {
        shimmy_format_clip(err, err_cap, "session: missing descriptor or backend");
        return 1;
    }
    Session *s = (Session *)calloc(1, sizeof *s);
    if (!s) {
        shimmy_format_clip(err, err_cap, "session: out of memory");
        return 1;
    }
    s->desc = desc;
    s->be = backend;
    s->width = SHIMMY_DEFAULT_WIDTH;
    s->height = SHIMMY_DEFAULT_HEIGHT;
    s->pipefd[0] = -1;
    s->pipefd[1] = -1;
    pthread_mutex_init(&s->mu, NULL);
    s->rgba = (uint8_t *)calloc((size_t)s->width * (size_t)s->height * 4u, 1);
    if (!s->rgba || !shimmy_linux_notify_pipe(s->pipefd)) {
        shimmy_format_clip(err, err_cap, "session: cannot allocate frame or pipe");
        session_free(s);
        return 1;
    }
    s->rctx = shimmy_render_create(err, err_cap);
    if (!s->rctx) {
        session_free(s);
        return 1;
    }

    char title[256];
    shimmy_format_clip(title, sizeof title, "%s Setup", shimmy_display_title(desc));
    char app_id[160];
    shimmy_format_clip(app_id, sizeof app_id, "%s-setup", (desc->id && desc->id[0]) ? desc->id : "game");
    /* Events can arrive while the backend opens, so the wizard state is ready first. */
    shimmy_wizard_init(&s->state, desc);
    s->ropts.hovered = SHIMMY_CTRL_NONE;
    s->ropts.focused = SHIMMY_CTRL_NONE;
    s->running = true;
    s->dirty = true;

    ShimmyLinuxWindowConfig cfg = {title, app_id, s->width, s->height, on_event, s};
    s->win = backend->open(&cfg, err, err_cap);
    if (!s->win) {
        shimmy_wizard_destroy(&s->state);
        session_free(s);
        return 1;
    }
    *opened = true;
    s->running = true;

    int rc = 0;
    while (s->running) {
        if (s->dirty && !render_and_present(s)) {
            shimmy_format_clip(err, err_cap, "cannot present a frame");
            rc = 1;
            break;
        }
        if (!wait_and_dispatch(s)) {
            shimmy_format_clip(err, err_cap, "display connection lost");
            rc = 1;
            break;
        }
    }

    /* The worker and portal threads reference the session, so join before teardown. */
    if (s->worker_active) {
        worker_finish(s);
    }
    if (s->portal_active) {
        pthread_join(s->portal_thread, NULL);
        s->portal_active = false;
    }
    backend->close(s->win);
    s->win = NULL;

    if (rc == 0 && s->launch_after_close && !shimmy_wizard_launch_installed_game(&s->state)) {
        shimmy_format_clip(err, err_cap, "the game is installed but did not start: %s", s->state.error_message);
        rc = 1;
    }
    shimmy_wizard_destroy(&s->state);
    session_free(s);
    return rc;
}
