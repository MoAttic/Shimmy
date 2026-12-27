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
#include "host/shimmy_host_env.h"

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

/** Buffer sizes and the bytes that travel down the notification pipe. */
enum {
    PICKER_MAX_ENTRIES = 512,
    ENTRY_NAME_BYTES = 256,
    PARENT_BYTES = 256,
    CAUSE_BYTES = 512,
    OPEN_CAUSE_BYTES = 768,
    TITLE_BYTES = 256,
    APP_ID_BYTES = 160,
    DRAIN_BYTES = 32,
    PIXEL_BYTES = 4,
    CONTROL_END = 0x20,
    DELETE_CHAR = 0x7F,
    NOTIFY_PROGRESS = 1,
    NOTIFY_INSTALLED = 2,
    NOTIFY_CHOSEN = 3
};

/** The geometry of the built in folder picker. */
enum {
    PICKER_ROW_H = 26,
    MODAL_WIDE_FROM = 560,
    MODAL_WIDE_MARGIN = 140,
    MODAL_NARROW_W = 420,
    MODAL_TALL_FROM = 420,
    MODAL_TALL_MARGIN = 100,
    MODAL_SHORT_H = 320,
    MODAL_RADIUS = 10,
    MODAL_PAD = 20,
    MODAL_WIDTH_INSET = 40,
    TITLE_Y = 16,
    TITLE_PX = 18,
    PATH_Y = 44,
    PATH_PX = 12,
    LIST_Y = 68,
    LIST_HEIGHT_INSET = 134,
    LIST_RADIUS = 6,
    ROW_INSET = 2,
    ROW_WIDTH_INSET = 4,
    ROW_TEXT_X = 10,
    ROW_TEXT_Y = 6,
    ROW_PX = 13,
    ROW_TEXT_INSET = 20,
    NOTE_FROM_BOTTOM = 40,
    NOTE_WIDTH_INSET = 264,
    CANCEL_FROM_RIGHT = 224,
    SELECT_FROM_RIGHT = 116,
    BUTTON_FROM_BOTTOM = 50,
    BUTTON_W = 96,
    BUTTON_H = 34,
    BUTTON_RADIUS = 6,
    BUTTON_TEXT_X = 24,
    BUTTON_TEXT_Y = 10,
    BUTTON_PX = 14,
    BUTTON_TEXT_W = 60
};

static const uint32_t OPAQUE = 0xFF000000u;
static const uint32_t SCRIM = 0xA0000000u;
static const uint32_t RGB_MASK = 0xFFFFFFu;
static const uint32_t DEFAULT_ACCENT = 0x2563EBu;
static const uint32_t WHITE = 0xFFFFFFu;
static const uint32_t PANEL = 0xF8FAFCu;
static const uint32_t EDGE = 0x94A3B8u;
static const uint32_t BORDER = 0xCBD5E1u;
static const uint32_t INK = 0x0F172Au;
static const uint32_t PATH_INK = 0x475569u;
static const uint32_t NOTE_INK = 0x991B1Bu;
static const uint32_t CANCEL_INK = 0x334155u;
static const uint32_t UTF8_TAIL_MASK = 0xC0u;
static const uint32_t UTF8_TAIL_MARK = 0x80u;

/** One folder the picker lists. */
typedef struct {
    char name[ENTRY_NAME_BYTES];
} PickerEntry;

/** The built in folder picker. */
typedef struct {
    bool open;
    char current_dir[SHIMMY_PATH_MAX];
    PickerEntry entries[PICKER_MAX_ENTRIES];
    int entry_count;
    int selected;
    int scroll;
    const char *note; /* Why the list is not the whole folder, or NULL. */
} OverlayPicker;

/** The worker runs on its own copy of the wizard state. Each progress step puts a copy into shown under
 * the session lock, and the window takes it from there, so no thread reads what the other writes. */
typedef struct {
    ShimmyWizardState state;
    ShimmyWizardState shown;
    bool has_shown;
    bool done;
} InstallWorker;

/** The portal chooser running on its thread and what it answered. */
typedef struct {
    char parent[PARENT_BYTES];
    char start_dir[SHIMMY_PATH_MAX];
    ShimmyPortalResult result;
    char path[SHIMMY_PATH_MAX];
    char err[CAUSE_BYTES];
    bool done;
} PortalJob;

/** Where the last drawn picker put its list and buttons. */
typedef struct {
    ShimmyRect list;
    ShimmyRect cancel;
    ShimmyRect select;
} PickerRects;

/** Everything one wizard window owns. */
typedef struct {
    const ShimmyGameDescriptor *desc;
    const ShimmyLinuxBackend *be;
    ShimmyLinuxWindow *win;
    ShimmyLinuxWindowConfig cfg;
    char title[TITLE_BYTES];
    char app_id[APP_ID_BYTES];
    ShimmyWizardState state;
    ShimmyRenderContext *rctx;
    ShimmyRenderOptions ropts;
    ShimmyRenderLayout layout;
    uint8_t *rgba;
    int width;
    int height;

    OverlayPicker picker;
    PickerRects rects;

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

/** Orders folders by name, with the parent first. */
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

/** Takes the folders that are not hidden, and links to folders. */
static bool picker_add_entry(const char *name, bool is_dir, void *userdata)
{
    OverlayPicker *pk = (OverlayPicker *)userdata;
    char full[SHIMMY_PATH_MAX];
    if (name[0] == '.' || !shimmy_fs_join(full, sizeof full, pk->current_dir, name)) {
        return true;
    }
    if (!is_dir && !shimmy_fs_is_dir(full)) {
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

/** Lists a folder into the picker. */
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

/** Opens the folder above the one the picker shows. */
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

/** Writes start_path or its parent, whichever is a folder, and leaves dir empty when neither is. */
static void existing_start(const char *start_path, char *dir, size_t cap)
{
    if (!shimmy_format(dir, cap, "%s", start_path) || shimmy_fs_is_dir(dir)) {
        return;
    }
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

/** Answers the directory to start browsing from: start_path itself, its parent, or HOME. */
static void picker_start_dir(const char *start_path, char *dir, size_t cap)
{
    dir[0] = '\0';
    if (start_path && start_path[0]) {
        existing_start(start_path, dir, cap);
    }
    if (!dir[0]) {
        const char *home = shimmy_host_env("HOME");
        if (!shimmy_format(dir, cap, "%s", (home && home[0]) ? home : "/")) {
            shimmy_format_clip(dir, cap, "/");
        }
    }
}

/** Opens the built in picker near a path. */
static void picker_open(OverlayPicker *pk, const char *start_path)
{
    memset(pk, 0, sizeof *pk);
    pk->open = true;
    char dir[SHIMMY_PATH_MAX];
    picker_start_dir(start_path, dir, sizeof dir);
    picker_load_dir(pk, dir);
}

/** The frame the picker draws over. */
typedef struct {
    ShimmyRenderContext *ctx;
    uint8_t *rgba;
    int w;
    int h;
    uint32_t accent;
} Overlay;

/** Where a line of text goes and how it looks. */
typedef struct {
    int x;
    int y;
    int px;
    uint32_t rgb;
    int max_width;
} TextLine;

/** Draws one line of text on the overlay. */
static void overlay_text(const Overlay *o, TextLine at, const char *text)
{
    shimmy_draw_text(o->ctx, o->rgba, o->w, o->h, at.x, at.y, at.px, at.rgb, text, at.max_width);
}

/** Draws a rounded panel with an outline. */
static void overlay_panel(const Overlay *o, ShimmyRect r, int radius, uint32_t fill, uint32_t edge)
{
    shimmy_draw_rounded_rect(o->rgba, o->w, o->h, r, radius, OPAQUE | fill);
    shimmy_draw_stroke_rect(o->rgba, o->w, o->h, r, OPAQUE | edge);
}

/** Draws the folders that fit in the list, with the selected one in the accent color. */
static void draw_rows(const Overlay *o, const OverlayPicker *pk, ShimmyRect list_r)
{
    /* The list is at least 186 pixels high, since the window holds mh at 320 or more. */
    unsigned visible = (unsigned)list_r.h / (unsigned)PICKER_ROW_H;
    for (unsigned row_at = 0; row_at < visible; ++row_at) {
        int i = (int)row_at;
        int idx = (int)((unsigned)pk->scroll + row_at);
        if (idx >= pk->entry_count) {
            break;
        }
        ShimmyRect row = {list_r.x + ROW_INSET, list_r.y + ROW_INSET + i * PICKER_ROW_H, list_r.w - ROW_WIDTH_INSET,
                          PICKER_ROW_H};
        bool sel = (idx == pk->selected);
        if (sel) {
            shimmy_draw_fill_rect(o->rgba, o->w, o->h, row, OPAQUE | o->accent);
        } else if (i % 2 == 1) {
            shimmy_draw_fill_rect(o->rgba, o->w, o->h, row, OPAQUE | PANEL);
        }
        TextLine at = {row.x + ROW_TEXT_X, row.y + ROW_TEXT_Y, ROW_PX, sel ? WHITE : INK, row.w - ROW_TEXT_INSET};
        overlay_text(o, at, pk->entries[idx].name);
    }
}

/** Draws the Cancel and Select buttons of the picker. */
static void draw_picker_buttons(const Overlay *o, const PickerRects *rects)
{
    ShimmyRect cancel = rects->cancel;
    overlay_panel(o, cancel, BUTTON_RADIUS, WHITE, BORDER);
    TextLine cancel_at = {cancel.x + BUTTON_TEXT_X, cancel.y + BUTTON_TEXT_Y, BUTTON_PX, CANCEL_INK, BUTTON_TEXT_W};
    overlay_text(o, cancel_at, "Cancel");

    ShimmyRect select = rects->select;
    shimmy_draw_rounded_rect(o->rgba, o->w, o->h, select, BUTTON_RADIUS, OPAQUE | o->accent);
    TextLine select_at = {select.x + BUTTON_TEXT_X, select.y + BUTTON_TEXT_Y, BUTTON_PX, WHITE, BUTTON_TEXT_W};
    overlay_text(o, select_at, "Select");
}

/** Draws the picker over the wizard and records where its list and buttons are. */
static void picker_render_overlay(const Overlay *o, const OverlayPicker *pk, PickerRects *rects)
{
    ShimmyRect scrim = {0, 0, o->w, o->h};
    shimmy_draw_fill_rect(o->rgba, o->w, o->h, scrim, SCRIM);

    int mw = o->w > MODAL_WIDE_FROM ? (int)((unsigned)o->w - (unsigned)MODAL_WIDE_MARGIN) : MODAL_NARROW_W;
    int mh = o->h > MODAL_TALL_FROM ? (int)((unsigned)o->h - (unsigned)MODAL_TALL_MARGIN) : MODAL_SHORT_H;
    int mx = (o->w - mw) / 2;
    int my = (o->h - mh) / 2;

    ShimmyRect modal = {mx, my, mw, mh};
    overlay_panel(o, modal, MODAL_RADIUS, PANEL, EDGE);

    overlay_text(o, (TextLine){mx + MODAL_PAD, my + TITLE_Y, TITLE_PX, INK, mw - MODAL_WIDTH_INSET}, k_folder_title);
    TextLine path_at = {mx + MODAL_PAD, my + PATH_Y, PATH_PX, PATH_INK, mw - MODAL_WIDTH_INSET};
    overlay_text(o, path_at, pk->current_dir);

    ShimmyRect list_r = {mx + MODAL_PAD, my + LIST_Y, mw - MODAL_WIDTH_INSET, mh - LIST_HEIGHT_INSET};
    overlay_panel(o, list_r, LIST_RADIUS, WHITE, BORDER);
    draw_rows(o, pk, list_r);

    if (pk->note) {
        TextLine note_at = {mx + MODAL_PAD, my + mh - NOTE_FROM_BOTTOM, PATH_PX, NOTE_INK, mw - NOTE_WIDTH_INSET};
        overlay_text(o, note_at, pk->note);
    }

    rects->list = list_r;
    rects->cancel = (ShimmyRect){mx + mw - CANCEL_FROM_RIGHT, my + mh - BUTTON_FROM_BOTTOM, BUTTON_W, BUTTON_H};
    rects->select = (ShimmyRect){mx + mw - SELECT_FROM_RIGHT, my + mh - BUTTON_FROM_BOTTOM, BUTTON_W, BUTTON_H};
    draw_picker_buttons(o, rects);
}

/** Tells whether a point lies inside a rectangle. */
static bool point_in_rect(ShimmyRect r, int x, int y)
{
    bool across = x >= r.x && x < r.x + r.w;
    bool down = y >= r.y && y < r.y + r.h;
    return across && down;
}

/** Opens the selected folder in the list. */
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

/** Takes the selected folder, or the open one when none is selected. */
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

/** Wakes the window loop from another thread. */
static void notify_main(Session *s, uint8_t byte)
{
    if (s->pipefd[1] >= 0 && write(s->pipefd[1], &byte, 1) < 0) {
        (void)errno;
    }
}

/** Runs on the worker thread after each progress step. */
static void worker_progress_cb(int percent, const char *stage, void *userdata)
{
    (void)percent;
    (void)stage;
    Session *s = (Session *)userdata;
    pthread_mutex_lock(&s->mu);
    s->worker.shown = s->worker.state;
    s->worker.has_shown = true;
    pthread_mutex_unlock(&s->mu);
    notify_main(s, NOTIFY_PROGRESS);
}

/** Runs the install and says when it ended. */
static void *worker_thread_main(void *arg)
{
    Session *s = (Session *)arg;
    shimmy_wizard_execute_install(&s->worker.state, worker_progress_cb, s);
    pthread_mutex_lock(&s->mu);
    s->worker.done = true;
    pthread_mutex_unlock(&s->mu);
    notify_main(s, NOTIFY_INSTALLED);
    return NULL;
}

/** Starts the install on a thread. Without a thread it runs in place. */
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

/** Asks the desktop portal for a folder and records the answer. */
static void *portal_thread_main(void *arg)
{
    Session *s = (Session *)arg;
    PortalJob *job = &s->portal;
    ShimmyPortalRequest req = {job->parent, k_folder_title, job->start_dir};
    char path[SHIMMY_PATH_MAX];
    char err[CAUSE_BYTES];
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
    notify_main(s, NOTIFY_CHOSEN);
    return NULL;
}

/** Opens the desktop portal chooser on a thread. The in-app overlay opens when the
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

/** Takes the answer of the portal, or falls back to the built in picker. */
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

/** Waits for the worker and takes its final state. */
static void worker_finish(Session *s)
{
    pthread_join(s->worker_thread, NULL);
    s->worker_active = false;
    s->worker.has_shown = false;
    shimmy_wizard_publish(&s->state, &s->worker.state);
}

/** Empties the notification pipe and applies what the threads reported. */
static void drain_notifications(Session *s)
{
    uint8_t drain[DRAIN_BYTES];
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

/** Takes the Next button: the next step, or the end of the wizard. */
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

/** Removes the last UTF-8 character from a NUL-terminated string. */
static void erase_last_utf8(char *s)
{
    size_t n = strlen(s);
    while (n > 0) {
        n--;
        unsigned char c = (unsigned char)s[n];
        if ((c & UTF8_TAIL_MASK) != UTF8_TAIL_MARK) {
            break;
        }
    }
    s[n] = '\0';
}

/** Rereads the version of the folder after the player edits it. */
static void field_edited(Session *s)
{
    shimmy_wizard_refresh_version(&s->state);
    s->dirty = true;
}

/** Scrolls the picker by one row within its list. */
static void picker_scroll(OverlayPicker *pk, int direction)
{
    if (direction < 0 && pk->scroll > 0) {
        pk->scroll--;
    } else if (direction > 0 && (unsigned)pk->scroll + 1u < (unsigned)pk->entry_count) {
        pk->scroll++;
    }
}

/** Selects the folder at a height of the list, or enters it when it is already selected. */
static void picker_click_list(Session *s, int y)
{
    OverlayPicker *pk = &s->picker;
    int idx = pk->scroll + (y - s->rects.list.y - ROW_INSET) / PICKER_ROW_H;
    if (idx < 0 || idx >= pk->entry_count) {
        return;
    }
    if (pk->selected == idx) {
        picker_enter(pk);
    } else {
        pk->selected = idx;
    }
}

/** Takes a primary click on the picker. */
static void picker_click(Session *s, int x, int y)
{
    OverlayPicker *pk = &s->picker;
    if (point_in_rect(s->rects.cancel, x, y)) {
        pk->open = false;
    } else if (point_in_rect(s->rects.select, x, y)) {
        picker_choose(pk, &s->state);
    } else if (point_in_rect(s->rects.list, x, y)) {
        picker_click_list(s, y);
    }
}

/** Moves the selection down and keeps it in view. */
static void picker_down(Session *s)
{
    OverlayPicker *pk = &s->picker;
    pk->selected++;
    int visible = s->rects.list.h / PICKER_ROW_H;
    if (visible > 0 && pk->selected >= pk->scroll + visible) {
        pk->scroll = pk->selected - visible + 1;
    }
}

/** Takes a named key while the picker is open. */
static void picker_key(Session *s, ShimmyLinuxKey key)
{
    OverlayPicker *pk = &s->picker;
    if (key == SHIMMY_KEY_ESCAPE) {
        pk->open = false;
    } else if (key == SHIMMY_KEY_UP && pk->selected > 0) {
        pk->selected--;
        if (pk->selected < pk->scroll) {
            pk->scroll = pk->selected;
        }
    } else if (key == SHIMMY_KEY_DOWN && (unsigned)pk->selected + 1u < (unsigned)pk->entry_count) {
        picker_down(s);
    } else if (key == SHIMMY_KEY_RETURN) {
        picker_choose(pk, &s->state);
    }
}

/** Routes one input event to the open picker. */
static void on_picker_event(Session *s, const ShimmyLinuxEvent *ev)
{
    if (ev->type == SHIMMY_LEV_SCROLL) {
        picker_scroll(&s->picker, ev->scroll);
    } else if (ev->type == SHIMMY_LEV_POINTER_BUTTON && ev->button == SHIMMY_BUTTON_PRIMARY) {
        picker_click(s, ev->x, ev->y);
    } else if (ev->type == SHIMMY_LEV_KEY) {
        picker_key(s, ev->key);
    } else {
        return;
    }
    s->dirty = true;
}

/** Opens a web link in the system browser through the portal, then xdg-open. */
static bool session_open_url(const char *url, void *ctx)
{
    Session *s = (Session *)ctx;
    char parent[PARENT_BYTES];
    parent[0] = '\0';
    if (s->be->parent_handle && !s->be->parent_handle(s->win, parent, sizeof parent)) {
        parent[0] = '\0';
    }
    char err[OPEN_CAUSE_BYTES];
    err[0] = '\0';
    if (shimmy_linux_open(parent, url, false, err, sizeof err)) {
        return true;
    }
    (void)fprintf(stderr, "cannot open %s: %s\n", url, err);
    return false;
}

/** Takes a primary click on the wizard. */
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

/** Takes a named key on the wizard. */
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

/** Appends a typed character to the install folder while its field has focus. */
static void on_text(Session *s, const char *text)
{
    char *field = s->state.install_dir;
    size_t add = strnlen(text, sizeof ((ShimmyLinuxEvent *)0)->text);
    bool typing = s->ropts.focused == SHIMMY_CTRL_DIR_FIELD && add != 0;
    bool control = (unsigned char)text[0] < CONTROL_END || text[0] == DELETE_CHAR;
    if (!typing || control) {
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

/** Follows the pointer: the hovered control and the hand over the support badge. */
static void on_motion(Session *s, int x, int y)
{
    ShimmyControlId h = shimmy_render_hit_test(&s->layout, x, y);
    if (h == s->ropts.hovered) {
        return;
    }
    bool was_badge = s->ropts.hovered == SHIMMY_CTRL_SUPPORT_LINK;
    bool on_badge = h == SHIMMY_CTRL_SUPPORT_LINK;
    if (was_badge != on_badge && s->be->set_pointer_hand) {
        s->be->set_pointer_hand(s->win, on_badge);
    }
    s->ropts.hovered = h;
    s->dirty = true;
}

/** Routes input to the open picker or to the wizard. */
static void on_input(Session *s, const ShimmyLinuxEvent *ev)
{
    if (s->picker.open) {
        on_picker_event(s, ev);
    } else if (ev->type == SHIMMY_LEV_POINTER_MOTION) {
        on_motion(s, ev->x, ev->y);
    } else if (ev->type == SHIMMY_LEV_POINTER_BUTTON && ev->button == SHIMMY_BUTTON_PRIMARY) {
        on_click(s, ev->x, ev->y);
    } else if (ev->type == SHIMMY_LEV_KEY) {
        on_key(s, ev->key);
    } else if (ev->type == SHIMMY_LEV_TEXT) {
        on_text(s, ev->text);
    }
}

/** Receives every event of the window. */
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
    if (s->win && !s->portal_active) {
        on_input(s, ev);
    }
}

/** Draws the wizard, and the picker over it when open, and shows the frame. */
static bool render_and_present(Session *s)
{
    if (!shimmy_render_wizard(s->rctx, &s->state, &s->ropts, s->rgba, s->width, s->height, &s->layout)) {
        return false;
    }
    if (s->picker.open) {
        uint32_t accent = s->desc->accent_rgb ? (s->desc->accent_rgb & RGB_MASK) : DEFAULT_ACCENT;
        Overlay overlay = {s->rctx, s->rgba, s->width, s->height, accent};
        picker_render_overlay(&overlay, &s->picker, &s->rects);
    }
    s->dirty = false;
    return s->be->present(s->win, s->rgba, s->width, s->height);
}

/** Tells whether the display connection failed with nothing left to read. */
static bool hung_up(short revents)
{
    bool failed = ((unsigned)revents & ((unsigned)POLLERR | (unsigned)POLLHUP)) != 0;
    bool readable = ((unsigned)revents & (unsigned)POLLIN) != 0;
    return failed && !readable;
}

/** Blocks on the backend fd and the notification pipe. Answers false when the display is lost. */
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
    if (rc > 0 && hung_up(fds[0].revents)) {
        return false;
    }
    return s->be->dispatch(s->win);
}

/** Joins the threads and releases everything the session owns. */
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

/** Makes a session with its frame, pipe and font, or answers null with the cause in err. */
static Session *session_new(const ShimmyGameDescriptor *desc, const ShimmyLinuxBackend *backend, char *err,
                            size_t err_cap)
{
    Session *s = (Session *)calloc(1, sizeof *s);
    if (!s) {
        shimmy_format_clip(err, err_cap, "session: out of memory");
        return NULL;
    }
    s->desc = desc;
    s->be = backend;
    s->width = SHIMMY_DEFAULT_WIDTH;
    s->height = SHIMMY_DEFAULT_HEIGHT;
    s->pipefd[0] = -1;
    s->pipefd[1] = -1;
    pthread_mutex_init(&s->mu, NULL);
    s->rgba = (uint8_t *)calloc((size_t)s->width * (size_t)s->height * PIXEL_BYTES, 1);
    if (!s->rgba || !shimmy_linux_notify_pipe(s->pipefd)) {
        shimmy_format_clip(err, err_cap, "session: cannot allocate frame or pipe");
        session_free(s);
        return NULL;
    }
    s->rctx = shimmy_render_create(err, err_cap);
    if (!s->rctx) {
        session_free(s);
        return NULL;
    }
    return s;
}

/** Sets up the wizard and opens its window. */
static bool session_open(Session *s, char *err, size_t err_cap)
{
    const ShimmyGameDescriptor *desc = s->desc;
    shimmy_format_clip(s->title, sizeof s->title, "%s Setup", shimmy_display_title(desc));
    shimmy_format_clip(s->app_id, sizeof s->app_id, "%s-setup", (desc->id && desc->id[0]) ? desc->id : "game");
    /* Events can arrive while the backend opens, so the wizard state is ready first. */
    shimmy_wizard_init(&s->state, desc);
    s->ropts.hovered = SHIMMY_CTRL_NONE;
    s->ropts.focused = SHIMMY_CTRL_NONE;
    s->running = true;
    s->dirty = true;

    s->cfg = (ShimmyLinuxWindowConfig){s->title, s->app_id, s->width, s->height, on_event, s};
    s->win = s->be->open(&s->cfg, err, err_cap);
    return s->win != NULL;
}

/** Draws and waits until the wizard ends. Answers 0, or 1 with the cause in err. */
static int session_loop(Session *s, char *err, size_t err_cap)
{
    while (s->running) {
        if (s->dirty && !render_and_present(s)) {
            shimmy_format_clip(err, err_cap, "cannot present a frame");
            return 1;
        }
        if (!wait_and_dispatch(s)) {
            shimmy_format_clip(err, err_cap, "display connection lost");
            return 1;
        }
    }
    return 0;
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
    Session *s = session_new(desc, backend, err, err_cap);
    if (!s) {
        return 1;
    }
    if (!session_open(s, err, err_cap)) {
        shimmy_wizard_destroy(&s->state);
        session_free(s);
        return 1;
    }
    *opened = true;
    s->running = true;

    int rc = session_loop(s, err, err_cap);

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
