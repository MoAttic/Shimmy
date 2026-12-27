/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_DIALOG_H
#define SHIMMY_DIALOG_H

/* One small dialog shared by the crash report and the uninstaller.
 *
 * The uninstaller's left pane carries the game brand (accent stripe, game icon, title, version,
 * caption). The crash report is plain, with no left pane, so it never looks like the installer. The
 * content carries a heading, a summary, optional radio choices, an optional scrolling text body,
 * a status line and up to four buttons. Linux draws it with the wizard renderer. Windows draws it
 * with native controls. Android has its own Activities. */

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
#define SHIMMY_DIALOG_TITLE_MAX 160
#define SHIMMY_DIALOG_CAPTION_MAX 64
#define SHIMMY_DIALOG_HEADING_MAX 160
#define SHIMMY_DIALOG_SUMMARY_MAX 512
#define SHIMMY_DIALOG_STATUS_MAX 256

/** What the dialog does after a button handler returns. */
typedef enum {
    SHIMMY_DIALOG_KEEP_OPEN = 0, /* Stay open, redraw. */
    SHIMMY_DIALOG_CLOSE = 1,     /* Close the dialog. */
    SHIMMY_DIALOG_RUN_WORK = 2   /* Run model->work on a worker thread, then model->work_done. */
} ShimmyDialogAfter;

/** One button of the dialog. */
typedef struct {
    const char *label;
    int id;
    bool primary;
    bool enabled;
} ShimmyDialogButton;

/* Platform services a button handler may call. Each platform dialog fills one. Tests fill a fake. */
typedef struct ShimmyDialogHost ShimmyDialogHost;
/** The platform calls behind one open dialog. */
struct ShimmyDialogHost {
    bool (*copy_text)(ShimmyDialogHost *host, const char *text);
    bool (*open_folder)(ShimmyDialogHost *host, const char *path);
    bool (*open_url)(ShimmyDialogHost *host, const char *url);
    void *ctx;
};
/** Puts text on the clipboard through the host. */
bool shimmy_dialog_copy_text(ShimmyDialogHost *host, const char *text);
/** Opens a folder through the host. */
bool shimmy_dialog_open_folder(ShimmyDialogHost *host, const char *path);
/** Opens a link through the host. */
bool shimmy_dialog_open_url(ShimmyDialogHost *host, const char *url);

typedef struct ShimmyDialogModel ShimmyDialogModel;

/** Everything one dialog shows and how it reacts. */
struct ShimmyDialogModel {
    const ShimmyGameDescriptor *desc;
    char window_title[SHIMMY_DIALOG_TITLE_MAX];
    char caption[SHIMMY_DIALOG_CAPTION_MAX]; /* Sidebar caption, e.g. "Crash Report". */
    char heading[SHIMMY_DIALOG_HEADING_MAX];
    char summary[SHIMMY_DIALOG_SUMMARY_MAX];
    const char *body; /* Scrolling text, NULL for none. */
    const char *choices[SHIMMY_DIALOG_MAX_CHOICES];
    size_t choice_count;
    int choice;
    ShimmyDialogButton buttons[SHIMMY_DIALOG_MAX_BUTTONS];
    size_t button_count;
    char status[SHIMMY_DIALOG_STATUS_MAX];
    bool status_is_error;
    bool busy; /* Set while work runs. Every button and choice is disabled. */
    bool plain; /* No brand sidebar: the content fills the window, as the crash report shows. */

    /* Optional support page behind the clickable support badge at the footer left, shown after
     * an uninstall. A NULL link_url hides the badge. */
    const char *link_url;

    ShimmyDialogAfter (*on_button)(ShimmyDialogModel *m, int id, ShimmyDialogHost *host);
    void (*on_choice)(ShimmyDialogModel *m); /* UI thread, after the player picks a choice. */
    void (*work)(ShimmyDialogModel *m);      /* Worker thread. Touches only its own userdata fields. */
    void (*work_done)(ShimmyDialogModel *m); /* UI thread, after work. */
    void *userdata;
};

/** Opens m->link_url through host->open_url. A failure names the link in the status line so the
 * player can type it. Answers true when the browser was asked to open it. */
bool shimmy_dialog_open_link(ShimmyDialogModel *m, ShimmyDialogHost *host);

/** Runs the dialog on the current desktop platform until it closes.
 * Answers 0 after a normal close, 1 when no window could open (cause on stderr). */
int shimmy_dialog_run(ShimmyDialogModel *m);

/* ---- Linux RGBA renderer (Linux GUI builds only) ---- */

#define SHIMMY_DIALOG_HIT_BUTTON 100
#define SHIMMY_DIALOG_HIT_CHOICE 200
#define SHIMMY_DIALOG_HIT_BODY 300
#define SHIMMY_DIALOG_HIT_LINK 400

/** One clickable region of a drawn dialog. */
typedef struct {
    int kind;  /* SHIMMY_DIALOG_HIT_* or 0. */
    int index; /* Button or choice index. */
    ShimmyRect rect;
    bool enabled;
} ShimmyDialogHit;

/** The clickable regions and body geometry of a drawn frame. */
typedef struct {
    ShimmyDialogHit hits[SHIMMY_DIALOG_MAX_BUTTONS + SHIMMY_DIALOG_MAX_CHOICES + 2];
    size_t hit_count;
    ShimmyRect body_rect;
    int body_visible_lines;
    int body_total_lines;
} ShimmyDialogLayout;

/** Draws the dialog into an RGBA8888 frame. hovered is a hit from shimmy_dialog_hit_test or NULL.
 * body_scroll is the first visible body line. */
bool shimmy_render_dialog(ShimmyRenderContext *ctx,
                          const ShimmyDialogModel *m,
                          const ShimmyDialogHit *hovered,
                          int body_scroll,
                          uint8_t *rgba,
                          int width,
                          int height,
                          ShimmyDialogLayout *layout);

/** Answers the brand sidebar width for a frame width, 0 for a plain dialog. */
int shimmy_dialog_sidebar_width(const ShimmyDialogModel *m, int width);

/** Answers the hit under x and y, or a hit with kind 0. */
ShimmyDialogHit shimmy_dialog_hit_test(const ShimmyDialogLayout *layout, int x, int y);

/** Counts the lines of a body text. */
int shimmy_dialog_count_lines(const char *text);

#ifdef __cplusplus
}
#endif

#endif
