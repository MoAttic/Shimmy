/* SPDX-License-Identifier: MIT */
/* X11 backend. It runs only after native Wayland could not open a window. libX11.so.6 is opened
 * with dlopen at that moment and every Xlib call goes through the resolved table, so no Shimmy
 * binary links an X11 library. The Xlib headers are needed to build, never to run. */

#include "shimmy/linux_backend.h"
#include "shimmy_linux_internal.h"
#include "shimmy_format.h"
#include "host/shimmy_host_env.h"

#include <dlfcn.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/cursorfont.h>
#include <X11/keysym.h>

/** Window placement, buffer sizes and pixel layout. */
enum {
    WINDOW_AT_PIXELS = 80,
    APP_ID_BYTES = 256,
    BYTES_PER_PIXEL = 4,
    ALPHA_AT = 3,
    OPAQUE_ALPHA = 0xFF,
    SCANLINE_PAD_BITS = 32,
    KEY_TEXT_BYTES = 16,
    FIRST_PRINTABLE = 0x20,
    DELETE_CHAR = 0x7F,
    ATOM_FORMAT_BITS = 32,
    TEXT_FORMAT_BITS = 8
};

static const char k_no_memory[] = "out of memory";

/* Every Xlib function the backend calls. The table carries the header's own prototypes. */
#define SHIMMY_XLIB_FUNCS(F)  \
    F(XOpenDisplay)           \
    F(XCloseDisplay)          \
    F(XCreateSimpleWindow)    \
    F(XDestroyWindow)         \
    F(XStoreName)             \
    F(XAllocClassHint)        \
    F(XSetClassHint)          \
    F(XAllocSizeHints)        \
    F(XSetWMNormalHints)      \
    F(XFree)                  \
    F(XInternAtom)            \
    F(XSetWMProtocols)        \
    F(XSelectInput)           \
    F(XMapWindow)             \
    F(XCreateGC)              \
    F(XFreeGC)                \
    F(XCreateImage)           \
    F(XPutImage)              \
    F(XFlush)                 \
    F(XPending)               \
    F(XNextEvent)             \
    F(XLookupString)          \
    F(XChangeProperty)        \
    F(XSendEvent)             \
    F(XSetSelectionOwner)     \
    F(XGetSelectionOwner)     \
    F(XCreateFontCursor)      \
    F(XDefineCursor)          \
    F(XUndefineCursor)        \
    F(XFreeCursor)

/** The Xlib calls found at run time. */
typedef struct {
/* NOLINTNEXTLINE(bugprone-macro-parentheses): a field name takes no parentheses. */
#define SHIMMY_XLIB_FIELD(fn) __typeof__(fn) *fn;
    SHIMMY_XLIB_FUNCS(SHIMMY_XLIB_FIELD)
#undef SHIMMY_XLIB_FIELD
} ShimmyXlib;

static void *g_xlib_handle;
static ShimmyXlib X;

/** Everything one X11 window owns. */
struct ShimmyLinuxWindow {
    ShimmyLinuxEventFn on_event;
    void *userdata;
    int width;
    int height;
    Display *dpy;
    Window win;
    GC gc;
    XImage *ximg;
    uint8_t *xbuf;
    Atom wm_delete;

    Atom a_clipboard;
    Atom a_targets;
    Atom a_utf8;
    Atom a_text_plain_utf8;
    Atom a_text_plain;
    Time last_input_time;
    char *clip_text;
    size_t clip_len;

    Cursor hand_cursor; /* The pointing hand over a clickable badge, made on first use. */
};

/** Switches between the arrow and the hand. */
static void x11_set_pointer_hand(ShimmyLinuxWindow *w, bool hand)
{
    if (!w || !w->dpy || !w->win) {
        return;
    }
    if (hand) {
        if (!w->hand_cursor) {
            w->hand_cursor = X.XCreateFontCursor(w->dpy, XC_hand2);
        }
        if (w->hand_cursor) {
            X.XDefineCursor(w->dpy, w->win, w->hand_cursor);
        }
    } else {
        X.XUndefineCursor(w->dpy, w->win);
    }
    X.XFlush(w->dpy);
}

/** Releases everything the window owns. Takes a half built window too. */
static void x11_close(ShimmyLinuxWindow *w)
{
    if (!w) {
        return;
    }
    free(w->clip_text);
    if (w->ximg) {
        w->ximg->data = NULL;
        XDestroyImage(w->ximg);
    }
    free(w->xbuf);
    if (w->dpy) {
        if (w->hand_cursor) {
            X.XFreeCursor(w->dpy, w->hand_cursor);
        }
        if (w->gc) {
            X.XFreeGC(w->dpy, w->gc);
        }
        if (w->win) {
            X.XDestroyWindow(w->dpy, w->win);
        }
        X.XCloseDisplay(w->dpy);
    }
    free(w);
}

/** Names the window for the window manager and fixes its size. */
static void set_window_hints(ShimmyLinuxWindow *w, const ShimmyLinuxWindowConfig *cfg)
{
    XClassHint *klass = X.XAllocClassHint();
    if (klass) {
        /* Xlib takes writable names. XSetClassHint copies them. */
        char app_id[APP_ID_BYTES];
        shimmy_format_clip(app_id, sizeof app_id, "%s", cfg->app_id ? cfg->app_id : "game-setup");
        klass->res_name = app_id;
        klass->res_class = app_id;
        X.XSetClassHint(w->dpy, w->win, klass);
        X.XFree(klass);
    }

    XSizeHints *hints = X.XAllocSizeHints();
    if (hints) {
        hints->flags = PMinSize | PMaxSize;
        hints->min_width = w->width;
        hints->max_width = w->width;
        hints->min_height = w->height;
        hints->max_height = w->height;
        X.XSetWMNormalHints(w->dpy, w->win, hints);
        X.XFree(hints);
    }
}

/** Asks for the atoms and events the window uses, and shows it. */
static void show_window(ShimmyLinuxWindow *w)
{
    w->wm_delete = X.XInternAtom(w->dpy, "WM_DELETE_WINDOW", False);
    w->a_clipboard = X.XInternAtom(w->dpy, "CLIPBOARD", False);
    w->a_targets = X.XInternAtom(w->dpy, "TARGETS", False);
    w->a_utf8 = X.XInternAtom(w->dpy, "UTF8_STRING", False);
    w->a_text_plain_utf8 = X.XInternAtom(w->dpy, "text/plain;charset=utf-8", False);
    w->a_text_plain = X.XInternAtom(w->dpy, "text/plain", False);
    X.XSetWMProtocols(w->dpy, w->win, &w->wm_delete, 1);
    X.XSelectInput(w->dpy, w->win,
                   ExposureMask | ButtonPressMask | PointerMotionMask | KeyPressMask | StructureNotifyMask |
                       LeaveWindowMask);
    X.XMapWindow(w->dpy, w->win);
}

/** Makes the image a frame is copied into. */
static bool create_image(ShimmyLinuxWindow *w, int screen, char *err, size_t err_cap)
{
    w->gc = X.XCreateGC(w->dpy, w->win, 0, NULL);
    w->xbuf = (uint8_t *)calloc((size_t)w->width * (size_t)w->height * BYTES_PER_PIXEL, 1);
    if (!w->xbuf) {
        shimmy_format_clip(err, err_cap, k_no_memory);
        return false;
    }
    w->ximg = X.XCreateImage(w->dpy, DefaultVisual(w->dpy, screen), (unsigned)DefaultDepth(w->dpy, screen), ZPixmap,
                             0, (char *)w->xbuf, (unsigned)w->width, (unsigned)w->height, SCANLINE_PAD_BITS, 0);
    if (!w->ximg) {
        shimmy_format_clip(err, err_cap, "XCreateImage failed for the default visual");
        return false;
    }
    return true;
}

/** Opens the window, or answers NULL with a cause in err. */
static ShimmyLinuxWindow *x11_open(const ShimmyLinuxWindowConfig *cfg, char *err, size_t err_cap)
{
    ShimmyLinuxWindow *w = (ShimmyLinuxWindow *)calloc(1, sizeof *w);
    if (!w) {
        shimmy_format_clip(err, err_cap, k_no_memory);
        return NULL;
    }
    w->on_event = cfg->on_event;
    w->userdata = cfg->userdata;
    w->width = cfg->width;
    w->height = cfg->height;

    w->dpy = X.XOpenDisplay(NULL);
    if (!w->dpy) {
        const char *name = shimmy_host_env("DISPLAY");
        shimmy_format_clip(err, err_cap, "cannot open X display %s", (name && name[0]) ? name : "(DISPLAY is unset)");
        x11_close(w);
        return NULL;
    }

    int screen = DefaultScreen(w->dpy);
    w->win = X.XCreateSimpleWindow(w->dpy, RootWindow(w->dpy, screen), WINDOW_AT_PIXELS, WINDOW_AT_PIXELS,
                                   (unsigned)w->width, (unsigned)w->height, 0, BlackPixel(w->dpy, screen),
                                   WhitePixel(w->dpy, screen));
    X.XStoreName(w->dpy, w->win, cfg->title ? cfg->title : "Setup");
    set_window_hints(w, cfg);
    show_window(w);
    if (!create_image(w, screen, err, err_cap)) {
        x11_close(w);
        return NULL;
    }
    X.XFlush(w->dpy);
    return w;
}

/** Answers the descriptor the session waits on. */
static int x11_wait_fd(ShimmyLinuxWindow *w)
{
    return ConnectionNumber(w->dpy);
}

/** Sends queued requests and says whether events already wait. */
static ShimmyLinuxWait x11_prepare_wait(ShimmyLinuxWindow *w)
{
    X.XFlush(w->dpy);
    return X.XPending(w->dpy) > 0 ? SHIMMY_WAIT_READY : SHIMMY_WAIT_POLL;
}

/** Hands an event to the session. */
static void emit(ShimmyLinuxWindow *w, ShimmyLinuxEvent *ev)
{
    if (w->on_event) {
        w->on_event(w->userdata, ev);
    }
}

/** Maps a key symbol to a named key, or none. */
static ShimmyLinuxKey named_key(KeySym ks)
{
    switch (ks) {
    case XK_Escape:
        return SHIMMY_KEY_ESCAPE;
    case XK_Return:
    case XK_KP_Enter:
        return SHIMMY_KEY_RETURN;
    case XK_BackSpace:
        return SHIMMY_KEY_BACKSPACE;
    case XK_Up:
    case XK_KP_Up:
        return SHIMMY_KEY_UP;
    case XK_Down:
    case XK_KP_Down:
        return SHIMMY_KEY_DOWN;
    case XK_Tab:
    case XK_ISO_Left_Tab:
        return SHIMMY_KEY_TAB;
    default:
        return SHIMMY_KEY_NONE;
    }
}

/** Reports a pressed key as a named key or as typed text. */
static void translate_key(ShimmyLinuxWindow *w, XKeyEvent *kev)
{
    char buf[KEY_TEXT_BYTES];
    KeySym ks = NoSymbol;
    int len = X.XLookupString(kev, buf, (int)sizeof buf - 1, &ks, NULL);
    ShimmyLinuxEvent ev;
    memset(&ev, 0, sizeof ev);
    ev.key = named_key(ks);
    if (ev.key != SHIMMY_KEY_NONE) {
        ev.type = SHIMMY_LEV_KEY;
        emit(w, &ev);
        return;
    }
    /* XLookupString answers Latin-1, so only ASCII passes as UTF-8 text. */
    if (len == 1 && (unsigned char)buf[0] >= FIRST_PRINTABLE && (unsigned char)buf[0] < DELETE_CHAR) {
        ev.type = SHIMMY_LEV_TEXT;
        ev.text[0] = buf[0];
        emit(w, &ev);
    }
}

/** Tells whether a reader asked for the text in a form this window writes. */
static bool is_text_target(const ShimmyLinuxWindow *w, Atom target)
{
    bool utf8 = target == w->a_utf8 || target == w->a_text_plain_utf8;
    return utf8 || target == w->a_text_plain || target == XA_STRING;
}

/** Answers one ICCCM selection request for the clipboard text this window owns. */
static void answer_selection(ShimmyLinuxWindow *w, const XSelectionRequestEvent *req)
{
    XSelectionEvent reply;
    memset(&reply, 0, sizeof reply);
    reply.type = SelectionNotify;
    reply.display = req->display;
    reply.requestor = req->requestor;
    reply.selection = req->selection;
    reply.target = req->target;
    reply.time = req->time;
    reply.property = None;
    Atom prop = req->property != None ? req->property : req->target;
    if (req->selection == w->a_clipboard && w->clip_text) {
        if (req->target == w->a_targets) {
            Atom offered[] = {w->a_targets, w->a_utf8, w->a_text_plain_utf8, w->a_text_plain, XA_STRING};
            X.XChangeProperty(w->dpy, req->requestor, prop, XA_ATOM, ATOM_FORMAT_BITS, PropModeReplace, (unsigned char *)offered,
                              (int)(sizeof offered / sizeof offered[0]));
            reply.property = prop;
        } else if (is_text_target(w, req->target)) {
            X.XChangeProperty(w->dpy, req->requestor, prop, req->target, TEXT_FORMAT_BITS, PropModeReplace,
                              (const unsigned char *)w->clip_text, (int)w->clip_len);
            reply.property = prop;
        }
    }
    X.XSendEvent(w->dpy, req->requestor, False, NoEventMask, (XEvent *)&reply);
    X.XFlush(w->dpy);
}

/** Offers text as the clipboard selection. */
static bool x11_set_clipboard(ShimmyLinuxWindow *w, const char *text, char *err, size_t err_cap)
{
    size_t len = strlen(text ? text : "");
    char *copy = (char *)malloc(len + 1);
    if (!copy) {
        shimmy_format_clip(err, err_cap, k_no_memory);
        return false;
    }
    memcpy(copy, text ? text : "", len + 1);
    free(w->clip_text);
    w->clip_text = copy;
    w->clip_len = len;
    X.XSetSelectionOwner(w->dpy, w->a_clipboard, w->win, w->last_input_time ? w->last_input_time : CurrentTime);
    if (X.XGetSelectionOwner(w->dpy, w->a_clipboard) != w->win) {
        shimmy_format_clip(err, err_cap, "the X server did not grant the CLIPBOARD selection");
        return false;
    }
    X.XFlush(w->dpy);
    return true;
}

/** Reports the pointer at a place, or outside the window. */
static void emit_motion(ShimmyLinuxWindow *w, int x, int y)
{
    ShimmyLinuxEvent ev;
    memset(&ev, 0, sizeof ev);
    ev.type = SHIMMY_LEV_POINTER_MOTION;
    ev.x = x;
    ev.y = y;
    emit(w, &ev);
}

/** Reports an event that carries only its type. */
static void emit_simple(ShimmyLinuxWindow *w, ShimmyLinuxEventType type)
{
    ShimmyLinuxEvent ev;
    memset(&ev, 0, sizeof ev);
    ev.type = type;
    emit(w, &ev);
}

/** Answers the button the session knows for an X button that is not a wheel. */
static int mapped_button(unsigned button)
{
    if (button == Button1) {
        return SHIMMY_BUTTON_PRIMARY;
    }
    if (button == Button2) {
        return SHIMMY_BUTTON_MIDDLE;
    }
    return SHIMMY_BUTTON_SECONDARY;
}

/** Reports a pressed button, or a wheel step. */
static void on_button(ShimmyLinuxWindow *w, const XButtonEvent *press)
{
    ShimmyLinuxEvent ev;
    memset(&ev, 0, sizeof ev);
    w->last_input_time = press->time;
    ev.x = press->x;
    ev.y = press->y;
    if (press->button == Button4 || press->button == Button5) {
        ev.type = SHIMMY_LEV_SCROLL;
        ev.scroll = (press->button == Button4) ? -1 : 1;
    } else {
        ev.type = SHIMMY_LEV_POINTER_BUTTON;
        ev.button = mapped_button(press->button);
    }
    emit(w, &ev);
}

/** Drops the clipboard text once another client owns the selection. */
static void on_selection_clear(ShimmyLinuxWindow *w, Atom selection)
{
    if (selection == w->a_clipboard) {
        free(w->clip_text);
        w->clip_text = NULL;
        w->clip_len = 0;
    }
}

/** Takes one X event. */
static void on_x_event(ShimmyLinuxWindow *w, XEvent *xe)
{
    switch (xe->type) {
    case Expose:
        emit_simple(w, SHIMMY_LEV_EXPOSE);
        break;
    case ClientMessage:
        if ((Atom)xe->xclient.data.l[0] == w->wm_delete) {
            emit_simple(w, SHIMMY_LEV_CLOSE);
        }
        break;
    case MotionNotify:
        emit_motion(w, xe->xmotion.x, xe->xmotion.y);
        break;
    case LeaveNotify:
        emit_motion(w, -1, -1);
        break;
    case SelectionRequest:
        answer_selection(w, &xe->xselectionrequest);
        break;
    case SelectionClear:
        on_selection_clear(w, xe->xselectionclear.selection);
        break;
    case ButtonPress:
        on_button(w, &xe->xbutton);
        break;
    case KeyPress:
        w->last_input_time = xe->xkey.time;
        translate_key(w, &xe->xkey);
        break;
    default:
        break;
    }
}

/** Takes every event that waits. */
static bool x11_dispatch(ShimmyLinuxWindow *w)
{
    while (X.XPending(w->dpy) > 0) {
        XEvent xe;
        X.XNextEvent(w->dpy, &xe);
        on_x_event(w, &xe);
    }
    return true;
}

/** Shows a frame of the window size. */
static bool x11_present(ShimmyLinuxWindow *w, const uint8_t *rgba, int width, int height)
{
    if (width != w->width || height != w->height) {
        return false;
    }
    size_t count = (size_t)width * (size_t)height;
    for (size_t i = 0; i < count; ++i) {
        const uint8_t *from = rgba + i * BYTES_PER_PIXEL;
        uint8_t *to = w->xbuf + i * BYTES_PER_PIXEL;
        to[0] = from[2];
        to[1] = from[1];
        to[2] = from[0];
        to[ALPHA_AT] = OPAQUE_ALPHA;
    }
    X.XPutImage(w->dpy, w->win, w->gc, w->ximg, 0, 0, 0, 0, (unsigned)width, (unsigned)height);
    X.XFlush(w->dpy);
    return true;
}

/** Writes the handle that names this window to the portal. */
static bool x11_parent_handle(ShimmyLinuxWindow *w, char *out, size_t out_cap)
{
    int n = snprintf(out, out_cap, "x11:%" PRIxMAX, (uintmax_t)w->win);
    return n > 0 && (size_t)n < out_cap;
}

static const ShimmyLinuxBackend g_x11_backend = {
    .name = "x11",
    .open = x11_open,
    .wait_fd = x11_wait_fd,
    .prepare_wait = x11_prepare_wait,
    .dispatch = x11_dispatch,
    .present = x11_present,
    .begin_move = NULL,
    .parent_handle = x11_parent_handle,
    .close = x11_close,
    .set_clipboard = x11_set_clipboard,
    .set_pointer_hand = x11_set_pointer_hand,
};

void shimmy_linux_x11_release(void)
{
    if (g_xlib_handle) {
        dlclose(g_xlib_handle);
    }
    g_xlib_handle = NULL;
    memset(&X, 0, sizeof X);
}

const ShimmyLinuxBackend *shimmy_linux_x11_acquire(const char *soname, char *err, size_t err_cap)
{
    shimmy_linux_x11_release();
    void *h = dlopen(soname, RTLD_LAZY | RTLD_LOCAL);
    if (!h) {
        const char *e = dlerror();
        shimmy_format_clip(err, err_cap, "cannot load %s: %s", soname, e ? e : "unknown dlopen error");
        return NULL;
    }
    void *sym;
#define SHIMMY_XLIB_RESOLVE(fn)                                       \
    sym = dlsym(h, #fn);                                              \
    if (!sym) {                                                       \
        shimmy_format_clip(err, err_cap, "%s lacks the symbol %s", soname, #fn); \
        dlclose(h);                                                   \
        memset(&X, 0, sizeof X);                                      \
        return NULL;                                                  \
    }                                                                 \
    memcpy((void *)&X.fn, (const void *)&sym, sizeof X.fn);
    SHIMMY_XLIB_FUNCS(SHIMMY_XLIB_RESOLVE)
#undef SHIMMY_XLIB_RESOLVE
    g_xlib_handle = h;
    return &g_x11_backend;
}
