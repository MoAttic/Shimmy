/* SPDX-License-Identifier: MIT */
/* X11 backend. It runs only after native Wayland could not open a window. libX11.so.6 is opened
 * with dlopen at that moment and every Xlib call goes through the resolved table, so no Shimmy
 * binary links an X11 library. The Xlib headers are needed to build, never to run. */

#include "shimmy/linux_backend.h"
#include "shimmy_linux_internal.h"
#include "shimmy_format.h"

#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/cursorfont.h>
#include <X11/keysym.h>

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

typedef struct {
/* NOLINTNEXTLINE(bugprone-macro-parentheses): a field name takes no parentheses. */
#define SHIMMY_XLIB_FIELD(fn) __typeof__(fn) *fn;
    SHIMMY_XLIB_FUNCS(SHIMMY_XLIB_FIELD)
#undef SHIMMY_XLIB_FIELD
} ShimmyXlib;

static void *g_xlib_handle;
static ShimmyXlib X;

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

static ShimmyLinuxWindow *x11_open(const ShimmyLinuxWindowConfig *cfg, char *err, size_t err_cap)
{
    ShimmyLinuxWindow *w = (ShimmyLinuxWindow *)calloc(1, sizeof *w);
    if (!w) {
        shimmy_format_clip(err, err_cap, "out of memory");
        return NULL;
    }
    w->on_event = cfg->on_event;
    w->userdata = cfg->userdata;
    w->width = cfg->width;
    w->height = cfg->height;

    w->dpy = X.XOpenDisplay(NULL);
    if (!w->dpy) {
        const char *name = getenv("DISPLAY");
        shimmy_format_clip(err, err_cap, "cannot open X display %s", (name && name[0]) ? name : "(DISPLAY is unset)");
        x11_close(w);
        return NULL;
    }

    int screen = DefaultScreen(w->dpy);
    w->win = X.XCreateSimpleWindow(w->dpy, RootWindow(w->dpy, screen), 80, 80, (unsigned)w->width,
                                   (unsigned)w->height, 0, BlackPixel(w->dpy, screen), WhitePixel(w->dpy, screen));
    X.XStoreName(w->dpy, w->win, cfg->title ? cfg->title : "Setup");

    XClassHint *klass = X.XAllocClassHint();
    if (klass) {
        /* Xlib takes writable names. XSetClassHint copies them. */
        char app_id[256];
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

    w->gc = X.XCreateGC(w->dpy, w->win, 0, NULL);
    w->xbuf = (uint8_t *)calloc((size_t)w->width * (size_t)w->height * 4u, 1);
    if (!w->xbuf) {
        shimmy_format_clip(err, err_cap, "out of memory");
        x11_close(w);
        return NULL;
    }
    w->ximg = X.XCreateImage(w->dpy, DefaultVisual(w->dpy, screen), (unsigned)DefaultDepth(w->dpy, screen), ZPixmap,
                             0, (char *)w->xbuf, (unsigned)w->width, (unsigned)w->height, 32, 0);
    if (!w->ximg) {
        shimmy_format_clip(err, err_cap, "XCreateImage failed for the default visual");
        x11_close(w);
        return NULL;
    }
    X.XFlush(w->dpy);
    return w;
}

static int x11_wait_fd(ShimmyLinuxWindow *w)
{
    return ConnectionNumber(w->dpy);
}

static ShimmyLinuxWait x11_prepare_wait(ShimmyLinuxWindow *w)
{
    X.XFlush(w->dpy);
    return X.XPending(w->dpy) > 0 ? SHIMMY_WAIT_READY : SHIMMY_WAIT_POLL;
}

static void emit(ShimmyLinuxWindow *w, ShimmyLinuxEvent *ev)
{
    if (w->on_event) {
        w->on_event(w->userdata, ev);
    }
}

static void translate_key(ShimmyLinuxWindow *w, XKeyEvent *kev)
{
    char buf[16];
    KeySym ks = NoSymbol;
    int len = X.XLookupString(kev, buf, (int)sizeof buf - 1, &ks, NULL);
    ShimmyLinuxEvent ev;
    memset(&ev, 0, sizeof ev);
    switch (ks) {
    case XK_Escape:
        ev.key = SHIMMY_KEY_ESCAPE;
        break;
    case XK_Return:
    case XK_KP_Enter:
        ev.key = SHIMMY_KEY_RETURN;
        break;
    case XK_BackSpace:
        ev.key = SHIMMY_KEY_BACKSPACE;
        break;
    case XK_Up:
    case XK_KP_Up:
        ev.key = SHIMMY_KEY_UP;
        break;
    case XK_Down:
    case XK_KP_Down:
        ev.key = SHIMMY_KEY_DOWN;
        break;
    case XK_Tab:
    case XK_ISO_Left_Tab:
        ev.key = SHIMMY_KEY_TAB;
        break;
    default:
        break;
    }
    if (ev.key != SHIMMY_KEY_NONE) {
        ev.type = SHIMMY_LEV_KEY;
        emit(w, &ev);
        return;
    }
    /* XLookupString answers Latin-1, so only ASCII passes as UTF-8 text. */
    if (len == 1 && (unsigned char)buf[0] >= 0x20u && (unsigned char)buf[0] < 0x7Fu) {
        ev.type = SHIMMY_LEV_TEXT;
        ev.text[0] = buf[0];
        emit(w, &ev);
    }
}

/* Answers one ICCCM selection request for the clipboard text this window owns. */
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
            X.XChangeProperty(w->dpy, req->requestor, prop, XA_ATOM, 32, PropModeReplace, (unsigned char *)offered,
                              (int)(sizeof offered / sizeof offered[0]));
            reply.property = prop;
        } else if (req->target == w->a_utf8 || req->target == w->a_text_plain_utf8 ||
                   req->target == w->a_text_plain || req->target == XA_STRING) {
            X.XChangeProperty(w->dpy, req->requestor, prop, req->target, 8, PropModeReplace,
                              (const unsigned char *)w->clip_text, (int)w->clip_len);
            reply.property = prop;
        }
    }
    X.XSendEvent(w->dpy, req->requestor, False, NoEventMask, (XEvent *)&reply);
    X.XFlush(w->dpy);
}

static bool x11_set_clipboard(ShimmyLinuxWindow *w, const char *text, char *err, size_t err_cap)
{
    size_t len = strlen(text ? text : "");
    char *copy = (char *)malloc(len + 1);
    if (!copy) {
        shimmy_format_clip(err, err_cap, "out of memory");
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

static bool x11_dispatch(ShimmyLinuxWindow *w)
{
    while (X.XPending(w->dpy) > 0) {
        XEvent xe;
        X.XNextEvent(w->dpy, &xe);
        ShimmyLinuxEvent ev;
        memset(&ev, 0, sizeof ev);
        switch (xe.type) {
        case Expose:
            ev.type = SHIMMY_LEV_EXPOSE;
            emit(w, &ev);
            break;
        case ClientMessage:
            if ((Atom)xe.xclient.data.l[0] == w->wm_delete) {
                ev.type = SHIMMY_LEV_CLOSE;
                emit(w, &ev);
            }
            break;
        case MotionNotify:
            ev.type = SHIMMY_LEV_POINTER_MOTION;
            ev.x = xe.xmotion.x;
            ev.y = xe.xmotion.y;
            emit(w, &ev);
            break;
        case LeaveNotify:
            ev.type = SHIMMY_LEV_POINTER_MOTION;
            ev.x = -1;
            ev.y = -1;
            emit(w, &ev);
            break;
        case SelectionRequest:
            answer_selection(w, &xe.xselectionrequest);
            break;
        case SelectionClear:
            if (xe.xselectionclear.selection == w->a_clipboard) {
                free(w->clip_text);
                w->clip_text = NULL;
                w->clip_len = 0;
            }
            break;
        case ButtonPress:
            w->last_input_time = xe.xbutton.time;
            ev.x = xe.xbutton.x;
            ev.y = xe.xbutton.y;
            if (xe.xbutton.button == Button4 || xe.xbutton.button == Button5) {
                ev.type = SHIMMY_LEV_SCROLL;
                ev.scroll = (xe.xbutton.button == Button4) ? -1 : 1;
            } else {
                ev.type = SHIMMY_LEV_POINTER_BUTTON;
                ev.button = (xe.xbutton.button == Button1)   ? SHIMMY_BUTTON_PRIMARY
                            : (xe.xbutton.button == Button2) ? SHIMMY_BUTTON_MIDDLE
                                                             : SHIMMY_BUTTON_SECONDARY;
            }
            emit(w, &ev);
            break;
        case KeyPress:
            w->last_input_time = xe.xkey.time;
            translate_key(w, &xe.xkey);
            break;
        default:
            break;
        }
    }
    return true;
}

static bool x11_present(ShimmyLinuxWindow *w, const uint8_t *rgba, int width, int height)
{
    if (width != w->width || height != w->height) {
        return false;
    }
    size_t count = (size_t)width * (size_t)height;
    for (size_t i = 0; i < count; ++i) {
        w->xbuf[i * 4 + 0] = rgba[i * 4 + 2];
        w->xbuf[i * 4 + 1] = rgba[i * 4 + 1];
        w->xbuf[i * 4 + 2] = rgba[i * 4 + 0];
        w->xbuf[i * 4 + 3] = 0xFF;
    }
    X.XPutImage(w->dpy, w->win, w->gc, w->ximg, 0, 0, 0, 0, (unsigned)width, (unsigned)height);
    X.XFlush(w->dpy);
    return true;
}

static bool x11_parent_handle(ShimmyLinuxWindow *w, char *out, size_t out_cap)
{
    int n = snprintf(out, out_cap, "x11:%lx", (unsigned long)w->win);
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
