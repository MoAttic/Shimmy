/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_LINUX_BACKEND_H
#define SHIMMY_LINUX_BACKEND_H

/* Linux display backend interface.
 *
 * The Linux wizard and dialog run one display independent session (state, worker, file picker)
 * on top of a ShimmyLinuxBackend vtable. Native Wayland runs first. X11 runs only when Wayland
 * cannot open a window, and loads libX11.so.6 with dlopen at that moment, so no Shimmy binary
 * links an X11 library. */

#include "shimmy/shimmy.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** The kind of one window event. */
typedef enum {
    SHIMMY_LEV_CLOSE = 1,          /* The user asked to close the window. */
    SHIMMY_LEV_EXPOSE = 2,         /* The window needs a fresh frame. */
    SHIMMY_LEV_POINTER_MOTION = 3, /* x and y hold the pointer position. */
    SHIMMY_LEV_POINTER_BUTTON = 4, /* button pressed at x and y. */
    SHIMMY_LEV_SCROLL = 5,         /* scroll is -1 for up and +1 for down. */
    SHIMMY_LEV_KEY = 6,            /* key holds a named key press. */
    SHIMMY_LEV_TEXT = 7            /* text holds one typed UTF-8 character. */
} ShimmyLinuxEventType;

/** The named keys a window reports. */
typedef enum {
    SHIMMY_KEY_NONE = 0,
    SHIMMY_KEY_ESCAPE = 1,
    SHIMMY_KEY_RETURN = 2,
    SHIMMY_KEY_BACKSPACE = 3,
    SHIMMY_KEY_UP = 4,
    SHIMMY_KEY_DOWN = 5,
    SHIMMY_KEY_TAB = 6
} ShimmyLinuxKey;

#define SHIMMY_BUTTON_PRIMARY 1
#define SHIMMY_BUTTON_MIDDLE 2
#define SHIMMY_BUTTON_SECONDARY 3
#define SHIMMY_LINUX_TEXT_MAX 8 /* One UTF-8 character and its NUL. */

/** One input or window event. */
typedef struct {
    ShimmyLinuxEventType type;
    int x;
    int y;
    int button;
    int scroll;
    ShimmyLinuxKey key;
    char text[SHIMMY_LINUX_TEXT_MAX];
} ShimmyLinuxEvent;

typedef void (*ShimmyLinuxEventFn)(void *userdata, const ShimmyLinuxEvent *ev);

/** What a backend needs to open its window. */
typedef struct {
    const char *title;  /* Window title. */
    const char *app_id; /* Desktop application id (Wayland app_id, X11 WM_CLASS). */
    int width;          /* Fixed logical width in pixels. */
    int height;         /* Fixed logical height in pixels. */
    ShimmyLinuxEventFn on_event;
    void *userdata;
} ShimmyLinuxWindowConfig;

typedef struct ShimmyLinuxWindow ShimmyLinuxWindow;

/** How the session waits for the next event. */
typedef enum {
    SHIMMY_WAIT_ERROR = -1, /* The display connection is lost. */
    SHIMMY_WAIT_POLL = 0,   /* Block on wait_fd until it is readable. */
    SHIMMY_WAIT_READY = 1   /* Events are queued, call dispatch without blocking. */
} ShimmyLinuxWait;

/** The calls one display system answers. */
typedef struct ShimmyLinuxBackend {
    const char *name; /* "wayland" or "x11" */

    /* Connects, maps a fixed size window and answers NULL with a cause in err on failure. */
    ShimmyLinuxWindow *(*open)(const ShimmyLinuxWindowConfig *cfg, char *err, size_t err_cap);
    /* File descriptor the session polls for readability, or -1 for none. */
    int (*wait_fd)(ShimmyLinuxWindow *win);
    /* Flushes requests and says whether the session must block on wait_fd. */
    ShimmyLinuxWait (*prepare_wait)(ShimmyLinuxWindow *win);
    /* Reads and delivers every ready event through cfg->on_event. False when the display is lost. */
    bool (*dispatch)(ShimmyLinuxWindow *win);
    /* Shows an RGBA8888 frame. rgba stays valid until the next present or close. */
    bool (*present)(ShimmyLinuxWindow *win, const uint8_t *rgba, int width, int height);
    /* Starts an interactive window move from the last button press. NULL when the WM moves windows. */
    void (*begin_move)(ShimmyLinuxWindow *win);
    /* Writes the portal parent window handle ("wayland:..." or "x11:..."). NULL or false for none. */
    bool (*parent_handle)(ShimmyLinuxWindow *win, char *out, size_t out_cap);
    void (*close)(ShimmyLinuxWindow *win);
    /* Offers UTF-8 text as the clipboard selection after a user input event. The window keeps
     * serving it until another client takes the selection or the window closes. NULL for none. */
    bool (*set_clipboard)(ShimmyLinuxWindow *win, const char *text, char *err, size_t err_cap);
    /* Shows the pointing hand while hand is true, as over the clickable support badge, else the
     * arrow. NULL when the backend keeps one cursor. */
    void (*set_pointer_hand)(ShimmyLinuxWindow *win, bool hand);
} ShimmyLinuxBackend;

/** Native Wayland backend (xdg-shell, wl_shm, wl_seat, xkbcommon). */
const ShimmyLinuxBackend *shimmy_linux_wayland_backend(void);

/** One backend in the selection order. acquire answers NULL with a cause when the backend is
 * absent. release undoes acquire after the backend ran or failed to open. */
typedef struct {
    const char *name;
    const ShimmyLinuxBackend *(*acquire)(void *ctx, char *err, size_t err_cap);
    void (*release)(void *ctx);
    void *ctx;
} ShimmyLinuxBackendCandidate;

#define SHIMMY_LINUX_MAX_CANDIDATES 2

/** Writes the default selection order: Wayland first, X11 second. Answers the number of
 * candidates written, or 0 when out_cap is below SHIMMY_LINUX_MAX_CANDIDATES. */
size_t shimmy_linux_default_candidates(ShimmyLinuxBackendCandidate *out, size_t out_cap);

/** Runs the wizard on the first candidate that acquires and opens a window. Later candidates
 * are never acquired once one opens. chosen receives the backend name that ran. Answers the
 * session exit code, or 1 with every candidate cause in err when none could start. */
int shimmy_linux_run_with(const ShimmyGameDescriptor *desc,
                          const ShimmyLinuxBackendCandidate *candidates,
                          size_t candidate_count,
                          char *chosen,
                          size_t chosen_cap,
                          char *err,
                          size_t err_cap);

/** Runs one wizard session on an acquired backend. Sets *opened to false and answers 1 with the
 * cause in err when the window cannot open. */
int shimmy_linux_session_run(const ShimmyGameDescriptor *desc,
                             const ShimmyLinuxBackend *backend,
                             bool *opened,
                             char *err,
                             size_t err_cap);

#ifdef __cplusplus
}
#endif

#endif
