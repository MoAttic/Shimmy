/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_DIALOG_H
#define SHIMMY_DIALOG_H

/* One small dialog shared by the crash report and the uninstaller.
 *
 * The uninstaller's left pane carries the game brand (accent stripe, game icon, title, version,
 * caption). The crash report is plain, with no left pane, so it never looks like the installer. The
 * content carries a heading, a summary, optional radio choices, an optional scrolling text body,
 * a status line and up to four buttons. Linux draws it with the wizard renderer on the Wayland or
 * X11 backend. Windows draws it with native controls. Android has its own Activities. */

#include "shimmy/render.h"
#include "shimmy/shimmy.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SHIMMY_DIALOG_MAX_BUTTONS 4
#define SHIMMY_DIALOG_MAX_CHOICES 3
#define SHIMMY_DIALOG_BODY_LINE_H 16

typedef enum {
    SHIMMY_DIALOG_KEEP_OPEN = 0, /* Stay open, redraw. */
    SHIMMY_DIALOG_CLOSE = 1,     /* Close the dialog. */
    SHIMMY_DIALOG_RUN_WORK = 2   /* Run model->work on a worker thread, then model->work_done. */
} ShimmyDialogAfter;

typedef struct {
    const char *label;
    int id;
    bool primary;
    bool enabled;
} ShimmyDialogButton;

/* Platform services a button handler may call. Each platform dialog fills one. Tests fill a fake. */
typedef struct ShimmyDialogHost ShimmyDialogHost;
struct ShimmyDialogHost {
    bool (*copy_text)(ShimmyDialogHost *host, const char *text);
    bool (*open_folder)(ShimmyDialogHost *host, const char *path);
    bool (*open_url)(ShimmyDialogHost *host, const char *url);
    void *ctx;
};
bool shimmy_dialog_copy_text(ShimmyDialogHost *host, const char *text);
bool shimmy_dialog_open_folder(ShimmyDialogHost *host, const char *path);
bool shimmy_dialog_open_url(ShimmyDialogHost *host, const char *url);

typedef struct ShimmyDialogModel ShimmyDialogModel;

struct ShimmyDialogModel {
    const ShimmyGameDescriptor *desc;
    char window_title[160];
    char caption[64]; /* Sidebar caption, e.g. "Crash Report". */
    char heading[160];
    char summary[512];
    const char *body; /* Scrolling text, NULL for none. */
    const char *choices[SHIMMY_DIALOG_MAX_CHOICES];
    size_t choice_count;
    int choice;
    ShimmyDialogButton buttons[SHIMMY_DIALOG_MAX_BUTTONS];
    size_t button_count;
    char status[256];
    bool status_is_error;
    bool busy; /* Set while work runs. Every button and choice is disabled. */
    bool plain; /* No brand sidebar: the content fills the window, as the crash report shows. */

    /* Optional web link at the footer left, e.g. the support page after an uninstall.
     * A NULL link_url hides it. link_caption is the plain text before the link. */
    const char *link_caption;
    const char *link_url;

    ShimmyDialogAfter (*on_button)(ShimmyDialogModel *m, int id, ShimmyDialogHost *host);
    void (*on_choice)(ShimmyDialogModel *m); /* UI thread, after the player picks a choice. */
    void (*work)(ShimmyDialogModel *m);      /* Worker thread. Touches only its own userdata fields. */
    void (*work_done)(ShimmyDialogModel *m); /* UI thread, after work. */
    void *userdata;
};

/* Opens m->link_url through host->open_url. A failure names the link in the status line so the
 * player can type it. Answers true when the browser was asked to open it. */
bool shimmy_dialog_open_link(ShimmyDialogModel *m, ShimmyDialogHost *host);

/* Runs the dialog on the current desktop platform until it closes.
 * Answers 0 after a normal close, 1 when no window could open (cause on stderr). */
int shimmy_dialog_run(ShimmyDialogModel *m);

/* ---- Linux RGBA renderer, shared with tests ---- */

#define SHIMMY_DIALOG_HIT_BUTTON 100
#define SHIMMY_DIALOG_HIT_CHOICE 200
#define SHIMMY_DIALOG_HIT_BODY 300
#define SHIMMY_DIALOG_HIT_LINK 400

typedef struct {
    int kind;  /* SHIMMY_DIALOG_HIT_* or 0. */
    int index; /* Button or choice index. */
    ShimmyRect rect;
    bool enabled;
} ShimmyDialogHit;

typedef struct {
    ShimmyDialogHit hits[SHIMMY_DIALOG_MAX_BUTTONS + SHIMMY_DIALOG_MAX_CHOICES + 2];
    size_t hit_count;
    ShimmyRect body_rect;
    int body_visible_lines;
    int body_total_lines;
} ShimmyDialogLayout;

/* Draws the dialog into an RGBA8888 frame. hovered is a hit from shimmy_dialog_hit_test or NULL.
 * body_scroll is the first visible body line. */
bool shimmy_render_dialog(ShimmyRenderContext *ctx,
                          const ShimmyDialogModel *m,
                          const ShimmyDialogHit *hovered,
                          int body_scroll,
                          uint8_t *rgba,
                          int width,
                          int height,
                          ShimmyDialogLayout *layout);

/* Answers the brand sidebar width for a frame width, 0 for a plain dialog. */
int shimmy_dialog_sidebar_width(const ShimmyDialogModel *m, int width);

/* Answers the hit under x and y, or a hit with kind 0. */
ShimmyDialogHit shimmy_dialog_hit_test(const ShimmyDialogLayout *layout, int x, int y);

/* Counts the lines of a body text. */
int shimmy_dialog_count_lines(const char *text);

#ifdef __cplusplus
}
#endif

#endif
