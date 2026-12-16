/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_DIALOG_H
#define SHIMMY_DIALOG_H

/* One small 2-pane dialog shared by the crash report and the uninstaller.
 *
 * The left pane carries the game brand (accent stripe, monogram, title, version, caption). The
 * right pane carries a heading, a summary, optional radio choices, an optional scrolling text body,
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

    ShimmyDialogAfter (*on_button)(ShimmyDialogModel *m, int id, ShimmyDialogHost *host);
    void (*on_choice)(ShimmyDialogModel *m); /* UI thread, after the player picks a choice. */
    void (*work)(ShimmyDialogModel *m);      /* Worker thread. Touches only its own userdata fields. */
    void (*work_done)(ShimmyDialogModel *m); /* UI thread, after work. */
    void *userdata;
};

/* Runs the dialog on the current desktop platform until it closes.
 * Answers 0 after a normal close, 1 when no window could open (cause on stderr). */
int shimmy_dialog_run(ShimmyDialogModel *m);

/* ---- Linux RGBA renderer, shared with tests ---- */

#define SHIMMY_DIALOG_HIT_BUTTON 100
#define SHIMMY_DIALOG_HIT_CHOICE 200
#define SHIMMY_DIALOG_HIT_BODY 300

typedef struct {
    int kind;  /* SHIMMY_DIALOG_HIT_* or 0. */
    int index; /* Button or choice index. */
    ShimmyRect rect;
    bool enabled;
} ShimmyDialogHit;

typedef struct {
    ShimmyDialogHit hits[SHIMMY_DIALOG_MAX_BUTTONS + SHIMMY_DIALOG_MAX_CHOICES + 1];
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

/* Answers the hit under x and y, or a hit with kind 0. */
ShimmyDialogHit shimmy_dialog_hit_test(const ShimmyDialogLayout *layout, int x, int y);

/* Counts the lines of a body text. */
int shimmy_dialog_count_lines(const char *text);

#ifdef __cplusplus
}
#endif

#endif
