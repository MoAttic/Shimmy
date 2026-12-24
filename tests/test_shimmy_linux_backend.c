/* SPDX-License-Identifier: MIT */
/* Linux display backend selection: Wayland always first, X11 second and only after Wayland
 * fails, libX11.so.6 opened with dlopen only at that moment, and a clean error naming every
 * cause when both are absent. */
#define _POSIX_C_SOURCE 200809L

#include "shimmy/linux_backend.h"
#include "shimmy/render.h"
#include "shimmy/shimmy.h"
#include "shimmy/wizard.h"
#include "shimmy_fs.h"
#include "shimmy_linux_internal.h"
#include "shimmy_portal.h"

#include <dlfcn.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int g_failures;

static void check(bool cond, const char *msg)
{
    if (!cond) {
        fprintf(stderr, "FAIL: %s\n", msg);
        g_failures++;
    }
}

static const ShimmyGameDescriptor k_desc = {
    .id = "backendtest",
    .title = "Backend Test",
    .version = "1.0.0",
    .accent_rgb = 0x2563EBu,
    .media_label = "ROM files",
    .media_filter = "*.z64",
};

/* ---- in-process fake backends ---- */

typedef struct {
    const char *name;
    bool open_fails;
    bool dispatch_fails;
    int acquires;
    int releases;
    int opens;
    int presents;
    int closes;
    int last_w;
    int last_h;
} FakeSpec;

static FakeSpec g_spec[2];

struct ShimmyLinuxWindow {
    FakeSpec *spec;
    ShimmyLinuxEventFn on_event;
    void *userdata;
};

static ShimmyLinuxWindow *open_with(FakeSpec *spec, const ShimmyLinuxWindowConfig *cfg, char *err, size_t cap)
{
    spec->opens++;
    if (spec->open_fails) {
        snprintf(err, cap, "no compositor for %s", spec->name);
        return NULL;
    }
    ShimmyLinuxWindow *w = (ShimmyLinuxWindow *)calloc(1, sizeof *w);
    w->spec = spec;
    w->on_event = cfg->on_event;
    w->userdata = cfg->userdata;
    check(cfg->width == SHIMMY_DEFAULT_WIDTH && cfg->height == SHIMMY_DEFAULT_HEIGHT, "window config is 860x560");
    check(cfg->title && strcmp(cfg->title, "Backend Test Setup") == 0, "window title names the game");
    check(cfg->app_id && strcmp(cfg->app_id, "backendtest-setup") == 0, "app id derives from the game id");
    return w;
}

static ShimmyLinuxWindow *open0(const ShimmyLinuxWindowConfig *c, char *e, size_t n)
{
    return open_with(&g_spec[0], c, e, n);
}

static ShimmyLinuxWindow *open1(const ShimmyLinuxWindowConfig *c, char *e, size_t n)
{
    return open_with(&g_spec[1], c, e, n);
}

static int fake_wait_fd(ShimmyLinuxWindow *w)
{
    (void)w;
    return -1;
}

static ShimmyLinuxWait fake_prepare(ShimmyLinuxWindow *w)
{
    (void)w;
    return SHIMMY_WAIT_READY;
}

static bool fake_dispatch(ShimmyLinuxWindow *w)
{
    if (w->spec->dispatch_fails)
        return false;
    ShimmyLinuxEvent ev;
    memset(&ev, 0, sizeof ev);
    ev.type = SHIMMY_LEV_POINTER_MOTION;
    ev.x = 10;
    ev.y = 10;
    w->on_event(w->userdata, &ev);
    ev.type = SHIMMY_LEV_CLOSE;
    w->on_event(w->userdata, &ev);
    return true;
}

static bool fake_present(ShimmyLinuxWindow *w, const uint8_t *rgba, int width, int height)
{
    check(rgba != NULL, "present receives a frame");
    w->spec->presents++;
    w->spec->last_w = width;
    w->spec->last_h = height;
    return true;
}

static void fake_close(ShimmyLinuxWindow *w)
{
    w->spec->closes++;
    free(w);
}

static const ShimmyLinuxBackend g_fake_backends[2] = {
    {.name = "wayland", .open = open0, .wait_fd = fake_wait_fd, .prepare_wait = fake_prepare,
     .dispatch = fake_dispatch, .present = fake_present, .close = fake_close},
    {.name = "x11", .open = open1, .wait_fd = fake_wait_fd, .prepare_wait = fake_prepare,
     .dispatch = fake_dispatch, .present = fake_present, .close = fake_close},
};

static const ShimmyLinuxBackend *fake_acquire(void *ctx, char *err, size_t cap)
{
    int idx = (int)(intptr_t)ctx;
    g_spec[idx].acquires++;
    if (!g_spec[idx].name) {
        snprintf(err, cap, "cannot load libshimmy-absent.so.6");
        return NULL;
    }
    return &g_fake_backends[idx];
}

static void fake_release(void *ctx)
{
    g_spec[(int)(intptr_t)ctx].releases++;
}

static void make_fake_candidates(ShimmyLinuxBackendCandidate c[2])
{
    c[0].name = "wayland";
    c[0].acquire = fake_acquire;
    c[0].release = fake_release;
    c[0].ctx = (void *)(intptr_t)0;
    c[1].name = "x11";
    c[1].acquire = fake_acquire;
    c[1].release = fake_release;
    c[1].ctx = (void *)(intptr_t)1;
}

static void reset_specs(void)
{
    memset(g_spec, 0, sizeof g_spec);
    g_spec[0].name = "wayland";
    g_spec[1].name = "x11";
}

/* ---- environment ---- */

static char g_tmp[256];

/* Points Wayland at a socket that does not exist and removes every X11 display. */
static void isolate_display_env(void)
{
    snprintf(g_tmp, sizeof g_tmp, "/tmp/shimmy_backend_test_%ld", (long)getpid());
    mkdir(g_tmp, 0700);
    setenv("XDG_RUNTIME_DIR", g_tmp, 1);
    setenv("HOME", g_tmp, 1);
    setenv("WAYLAND_DISPLAY", "shimmy-test-absent", 1);
    unsetenv("WAYLAND_SOCKET");
    unsetenv("DISPLAY");
}

/* ---- tests ---- */

static void test_default_order(void)
{
    ShimmyLinuxBackendCandidate c[SHIMMY_LINUX_MAX_CANDIDATES];
    size_t n = shimmy_linux_default_candidates(c, SHIMMY_LINUX_MAX_CANDIDATES);
    check(n == 2, "default order has two candidates");
    check(n >= 1 && strcmp(c[0].name, "wayland") == 0, "wayland is the first candidate");
    check(n >= 2 && strcmp(c[1].name, "x11") == 0, "x11 is the second candidate");
    check(shimmy_linux_default_candidates(c, 1) == 0, "too small an output answers zero");
    const ShimmyLinuxBackend *wl = shimmy_linux_wayland_backend();
    check(wl && strcmp(wl->name, "wayland") == 0, "wayland backend is built into the core");
    check(wl && wl->begin_move != NULL && wl->parent_handle != NULL, "wayland serves move and portal parent");
}

static void test_wayland_first_never_touches_x11(void)
{
    reset_specs();
    ShimmyLinuxBackendCandidate c[2];
    make_fake_candidates(c);
    char chosen[32];
    char err[512];
    int rc = shimmy_linux_run_with(&k_desc, c, 2, chosen, sizeof chosen, err, sizeof err);
    check(rc == 0, "wayland session exits 0 on close");
    check(strcmp(chosen, "wayland") == 0, "wayland is chosen when it opens");
    check(g_spec[1].acquires == 0, "x11 is never acquired when wayland opens");
    check(g_spec[0].presents >= 1, "wayland window got a frame");
    check(g_spec[0].last_w == SHIMMY_DEFAULT_WIDTH && g_spec[0].last_h == SHIMMY_DEFAULT_HEIGHT,
          "frame is the 2-pane wizard size");
    check(g_spec[0].closes == 1 && g_spec[0].releases == 1, "wayland window closed and released once");
}

static void test_fallback_when_wayland_open_fails(void)
{
    reset_specs();
    g_spec[0].open_fails = true;
    ShimmyLinuxBackendCandidate c[2];
    make_fake_candidates(c);
    char chosen[32];
    char err[512];
    int rc = shimmy_linux_run_with(&k_desc, c, 2, chosen, sizeof chosen, err, sizeof err);
    check(rc == 0, "fallback session exits 0");
    check(strcmp(chosen, "x11") == 0, "x11 runs after wayland fails to open");
    check(g_spec[0].opens == 1 && g_spec[0].presents == 0, "wayland was tried first and showed nothing");
    check(g_spec[0].releases == 1, "failed wayland backend is released before the fallback");
    check(g_spec[1].acquires == 1 && g_spec[1].presents >= 1 && g_spec[1].closes == 1, "x11 ran the wizard");
}

static void test_fallback_when_wayland_acquire_fails(void)
{
    reset_specs();
    g_spec[0].name = NULL;
    ShimmyLinuxBackendCandidate c[2];
    make_fake_candidates(c);
    char chosen[32];
    char err[512];
    int rc = shimmy_linux_run_with(&k_desc, c, 2, chosen, sizeof chosen, err, sizeof err);
    check(rc == 0 && strcmp(chosen, "x11") == 0, "x11 runs when wayland is absent");
    check(g_spec[0].releases == 0, "an absent backend is not released");
}

static void test_clean_error_when_both_absent(void)
{
    reset_specs();
    g_spec[0].open_fails = true;
    g_spec[1].name = NULL;
    ShimmyLinuxBackendCandidate c[2];
    make_fake_candidates(c);
    char chosen[32];
    char err[1024];
    int rc = shimmy_linux_run_with(&k_desc, c, 2, chosen, sizeof chosen, err, sizeof err);
    check(rc == 1, "no backend answers 1");
    check(chosen[0] == '\0', "nothing is chosen");
    check(strstr(err, "no display backend could start") != NULL, "error names the failure");
    const char *wl = strstr(err, "wayland: no compositor for wayland");
    const char *x = strstr(err, "x11: cannot load libshimmy-absent.so.6");
    check(wl != NULL, "error carries the wayland cause");
    check(x != NULL, "error carries the x11 cause");
    check(wl && x && wl < x, "causes are listed in selection order");
}

static void test_no_fallback_after_window_opened(void)
{
    reset_specs();
    g_spec[0].dispatch_fails = true;
    ShimmyLinuxBackendCandidate c[2];
    make_fake_candidates(c);
    char chosen[32];
    char err[512];
    int rc = shimmy_linux_run_with(&k_desc, c, 2, chosen, sizeof chosen, err, sizeof err);
    check(rc == 1, "lost display answers 1");
    check(strcmp(chosen, "wayland") == 0, "the backend that opened is reported");
    check(strstr(err, "wayland: display connection lost") != NULL, "error names the lost display");
    check(g_spec[1].acquires == 0, "a lost display never starts a second window");
}

static void test_real_wayland_fails_cleanly(void)
{
    const ShimmyLinuxBackend *wl = shimmy_linux_wayland_backend();
    bool opened = true;
    char err[512];
    err[0] = '\0';
    int rc = shimmy_linux_session_run(&k_desc, wl, &opened, err, sizeof err);
    check(rc == 1 && !opened, "real wayland backend reports no window without a compositor");
    check(strstr(err, "cannot connect to compositor socket shimmy-test-absent") != NULL,
          "real wayland error names the socket");
}

/* True when libX11.so.6 is mapped into this process right now. */
static bool libx11_mapped(void)
{
    void *h = dlopen(SHIMMY_LINUX_X11_SONAME, RTLD_NOW | RTLD_NOLOAD);
    if (h)
        dlclose(h);
    return h != NULL;
}

static void test_core_starts_without_libx11(void)
{
    check(!libx11_mapped(), "libX11 is not mapped before the X11 backend is acquired");
}

static void test_x11_missing_library(void)
{
    char err[512];
    err[0] = '\0';
    const ShimmyLinuxBackend *be = shimmy_linux_x11_acquire("libshimmy-absent.so.6", err, sizeof err);
    check(be == NULL, "a missing X11 library answers NULL");
    check(strstr(err, "cannot load libshimmy-absent.so.6") != NULL, "the cause names the missing library");
    shimmy_linux_x11_release();
}

static void test_x11_missing_symbol(void)
{
    char err[512];
    err[0] = '\0';
    const ShimmyLinuxBackend *be = shimmy_linux_x11_acquire("libc.so.6", err, sizeof err);
    check(be == NULL, "a library without Xlib answers NULL");
    check(strstr(err, "libc.so.6 lacks the symbol XOpenDisplay") != NULL, "the cause names the first missing symbol");
    shimmy_linux_x11_release();
}

static void test_x11_real_dlopen(void)
{
    char err[512];
    err[0] = '\0';
    const ShimmyLinuxBackend *be = shimmy_linux_x11_acquire(SHIMMY_LINUX_X11_SONAME, err, sizeof err);
    check(be != NULL, "libX11.so.6 loads with dlopen and every Xlib symbol resolves");
    if (!be) {
        fprintf(stderr, "x11 acquire said: %s\n", err);
        return;
    }
    check(libx11_mapped(), "acquire maps libX11");
    check(strcmp(be->name, "x11") == 0, "the X11 backend is named x11");
    check(be->begin_move == NULL, "x11 leaves window moves to the window manager");
    check(be->parent_handle != NULL && be->set_clipboard != NULL, "x11 serves a portal parent and the clipboard");
    ShimmyLinuxWindowConfig cfg = {"t", "t", 10, 10, NULL, NULL};
    ShimmyLinuxWindow *w = be->open(&cfg, err, sizeof err);
    check(w == NULL && strstr(err, "cannot open X display (DISPLAY is unset)") != NULL,
          "x11 open fails cleanly without DISPLAY");
    shimmy_linux_x11_release();
    check(!libx11_mapped(), "release unmaps libX11");
}

/* Wraps the real X11 candidate to see the process state at the moment it is acquired. */
static int g_x11_acquires;
static bool g_x11_mapped_before_acquire;
static ShimmyLinuxBackendCandidate g_real_x11;

static const ShimmyLinuxBackend *probe_x11_acquire(void *ctx, char *err, size_t cap)
{
    (void)ctx;
    g_x11_acquires++;
    g_x11_mapped_before_acquire = libx11_mapped();
    return g_real_x11.acquire(g_real_x11.ctx, err, cap);
}

static void probe_x11_release(void *ctx)
{
    (void)ctx;
    g_real_x11.release(g_real_x11.ctx);
}

static void test_default_wayland_then_x11(void)
{
    ShimmyLinuxBackendCandidate c[SHIMMY_LINUX_MAX_CANDIDATES];
    size_t n = shimmy_linux_default_candidates(c, SHIMMY_LINUX_MAX_CANDIDATES);
    g_real_x11 = c[1];
    c[1].acquire = probe_x11_acquire;
    c[1].release = probe_x11_release;
    char chosen[32];
    char err[2304];
    int rc = shimmy_linux_run_with(&k_desc, c, n, chosen, sizeof chosen, err, sizeof err);
    check(rc == 1, "default order with no display answers 1");
    check(g_x11_acquires == 1, "x11 is acquired once, after wayland failed");
    check(!g_x11_mapped_before_acquire, "libX11 is still unmapped when wayland has failed");
    const char *wl = strstr(err, "wayland: cannot connect to compositor socket shimmy-test-absent");
    const char *x = strstr(err, "x11: cannot open X display (DISPLAY is unset)");
    check(wl != NULL, "default error carries the wayland cause");
    check(x != NULL, "default error carries the x11 cause from the real libX11");
    check(wl && x && wl < x, "default error lists wayland before x11");
    check(strstr(err, "Fix: run inside a Wayland session, or an X11 session with libX11.so.6 installed.") != NULL,
          "default error names both cures");
    check(!libx11_mapped(), "libX11 is released after the X11 window failed to open");
    if (g_failures)
        fprintf(stderr, "default error was:\n%s\n", err);
}

static void test_portal_helpers(void)
{
    char out[256];
    check(shimmy_portal_uri_to_path("file:///players/a%20b/rom.z64", out, sizeof out) &&
              strcmp(out, "/players/a b/rom.z64") == 0,
          "file URI decodes escapes");
    check(shimmy_portal_uri_to_path("file://localhost/share/x", out, sizeof out) && strcmp(out, "/share/x") == 0,
          "localhost file URI decodes");
    check(!shimmy_portal_uri_to_path("https://example.org/x", out, sizeof out), "non file URI is refused");
    check(!shimmy_portal_uri_to_path("file:///bad%2", out, sizeof out), "short escape is refused");
    check(!shimmy_portal_uri_to_path("file:///nul%00x", out, sizeof out), "NUL escape is refused");
    check(!shimmy_portal_uri_to_path("file:///long/path", out, 6), "small output is refused");
    check(shimmy_portal_request_path(":1.42", "shimmy7_1", out, sizeof out) &&
              strcmp(out, "/org/freedesktop/portal/desktop/request/1_42/shimmy7_1") == 0,
          "request path follows the portal rule");
}

/* ---- wizard session: the Finish screen's support link ---- */

static bool ok_validate(const char *path, char *ek, size_t ekc, char *el, size_t elc, char *err, size_t errc,
                        void *ud)
{
    (void)path;
    (void)ek;
    (void)ekc;
    (void)el;
    (void)elc;
    (void)err;
    (void)errc;
    (void)ud;
    return true;
}

static bool ok_shortcuts(const ShimmyGameDescriptor *desc, const char *dir, const char *bin, const char *icon,
                         bool desktop, bool menu, char *err, size_t errc, void *ud)
{
    (void)desc;
    (void)dir;
    (void)bin;
    (void)icon;
    (void)desktop;
    (void)menu;
    (void)err;
    (void)errc;
    (void)ud;
    return true;
}

/* Accent differs from the badge color, so badge colored pixels come only from the badge. */
static const ShimmyGameDescriptor k_link_desc = {
    .id = "linktest",
    .title = "Link Test",
    .version = "1.0.0",
    .accent_rgb = 0xE11D48u,
    .media_label = "ROM files",
    .media_filter = "*.z64",
    .validate_media = ok_validate,
    .register_shortcuts = ok_shortcuts,
};

typedef struct {
    ShimmyLinuxEvent events[12];
    int count;
    int next;
    int wait_at; /* This event waits until a Finish frame with the link was presented. */
    ShimmyRect link;
    bool finish_seen;
    int presents;
    int closes;
    int hand_on;
    int hand_off;
    int wait_parse_at; /* The event index held until the Parsing bar shows full. */
    bool parse_seen;
} WizardScript;

static WizardScript g_ws;

static ShimmyLinuxWindow *ws_open(const ShimmyLinuxWindowConfig *cfg, char *err, size_t cap)
{
    (void)err;
    (void)cap;
    ShimmyLinuxWindow *w = (ShimmyLinuxWindow *)calloc(1, sizeof *w);
    w->on_event = cfg->on_event;
    w->userdata = cfg->userdata;
    return w;
}

static bool ws_dispatch(ShimmyLinuxWindow *w)
{
    ShimmyLinuxEvent ev;
    if (g_ws.next < g_ws.count) {
        if (g_ws.next == g_ws.wait_at && !g_ws.finish_seen)
            return true;
        if (g_ws.next == g_ws.wait_parse_at && !g_ws.parse_seen)
            return true;
        w->on_event(w->userdata, &g_ws.events[g_ws.next++]);
        return true;
    }
    memset(&ev, 0, sizeof ev);
    ev.type = SHIMMY_LEV_CLOSE;
    w->on_event(w->userdata, &ev);
    return true;
}

/* The Finish frame shows when the badge's f57873 field sits at the badge's top left corner. */
static bool ws_present(ShimmyLinuxWindow *w, const uint8_t *rgba, int width, int height)
{
    (void)w;
    g_ws.presents++;
    /* Parsing is done when its one overall bar is filled at the right end of the track. */
    if (width > 40 && height > 90) {
        const uint8_t *bp = rgba + ((size_t)(height - 68 - 16 - 20 + 10) * (size_t)width + (size_t)(width - 42)) * 4u;
        if (bp[0] == 0xE1 && bp[1] == 0x1D && bp[2] == 0x48)
            g_ws.parse_seen = true;
    }
    int ux = g_ws.link.x;
    int uy = g_ws.link.y;
    if (ux >= 0 && uy >= 0 && ux < width && uy < height) {
        const uint8_t *p = rgba + ((size_t)uy * (size_t)width + (size_t)ux) * 4u;
        if (p[0] == 0xF5 && p[1] == 0x78 && p[2] == 0x73)
            g_ws.finish_seen = true;
    }
    return true;
}

static void ws_pointer_hand(ShimmyLinuxWindow *w, bool hand)
{
    (void)w;
    if (hand)
        g_ws.hand_on++;
    else
        g_ws.hand_off++;
}

static void ws_close(ShimmyLinuxWindow *w)
{
    g_ws.closes++;
    free(w);
}

static const ShimmyLinuxBackend g_ws_backend = {
    .name = "script",
    .open = ws_open,
    .wait_fd = fake_wait_fd,
    .prepare_wait = fake_prepare,
    .dispatch = ws_dispatch,
    .present = ws_present,
    .close = ws_close,
    .set_pointer_hand = ws_pointer_hand,
};

static int g_link_opens;
static bool g_link_folder;
static char g_link_target[256];

static bool fake_open(const char *parent, const char *target, bool folder, char *err, size_t err_cap)
{
    (void)parent;
    (void)err;
    (void)err_cap;
    g_link_opens++;
    g_link_folder = folder;
    snprintf(g_link_target, sizeof g_link_target, "%s", target);
    return true;
}

static ShimmyLinuxEvent ws_key(ShimmyLinuxKey k)
{
    ShimmyLinuxEvent ev;
    memset(&ev, 0, sizeof ev);
    ev.type = SHIMMY_LEV_KEY;
    ev.key = k;
    return ev;
}

static ShimmyLinuxEvent ws_motion(int x, int y)
{
    ShimmyLinuxEvent ev;
    memset(&ev, 0, sizeof ev);
    ev.type = SHIMMY_LEV_POINTER_MOTION;
    ev.x = x;
    ev.y = y;
    return ev;
}

static ShimmyLinuxEvent ws_click(int x, int y)
{
    ShimmyLinuxEvent ev;
    memset(&ev, 0, sizeof ev);
    ev.type = SHIMMY_LEV_POINTER_BUTTON;
    ev.button = SHIMMY_BUTTON_PRIMARY;
    ev.x = x;
    ev.y = y;
    return ev;
}

/* Types a media path, walks the wizard through a real install on the worker thread, then clicks
 * the support link on the Finish screen. The opener seam records the browser request. */
static void test_session_support_link(void)
{
    char data_home[512];
    snprintf(data_home, sizeof data_home, "%s/data", g_tmp);
    setenv("XDG_DATA_HOME", data_home, 1);

    ShimmyWizardState ref;
    shimmy_wizard_init(&ref, &k_link_desc);
    ref.step = SHIMMY_STEP_COMPLETE;
    ref.install_succeeded = true;
    uint8_t *rgba = (uint8_t *)calloc((size_t)SHIMMY_DEFAULT_WIDTH * SHIMMY_DEFAULT_HEIGHT * 4u, 1);
    ShimmyRenderLayout layout;
    /* The session draws with a real context, so the link width matches only with one here. */
    ShimmyRenderContext *rctx = shimmy_render_create(NULL, 0);
    shimmy_render_wizard(rctx, &ref, NULL, rgba, SHIMMY_DEFAULT_WIDTH, SHIMMY_DEFAULT_HEIGHT, &layout);
    shimmy_render_destroy(rctx);
    free(rgba);
    shimmy_wizard_destroy(&ref);

    memset(&g_ws, 0, sizeof g_ws);
    g_ws.link.x = -100;
    for (size_t i = 0; i < layout.region_count; ++i)
        if (layout.regions[i].id == SHIMMY_CTRL_SUPPORT_LINK)
            g_ws.link = layout.regions[i].rect;
    check(g_ws.link.x > 0, "the Finish frame has a support link rect");

    int n = 0;
    g_ws.events[n++] = ws_key(SHIMMY_KEY_TAB);
    g_ws.events[n].type = SHIMMY_LEV_TEXT;
    snprintf(g_ws.events[n++].text, sizeof g_ws.events[0].text, "a.z64");
    g_ws.events[n++] = ws_key(SHIMMY_KEY_RETURN); /* validates the typed media */
    g_ws.events[n++] = ws_click(5, 5);            /* clears the field focus */
    g_ws.events[n++] = ws_key(SHIMMY_KEY_RETURN); /* Parsing */
    g_ws.wait_parse_at = n;
    g_ws.events[n++] = ws_key(SHIMMY_KEY_RETURN); /* Install Options once the parse ends */
    g_ws.events[n++] = ws_key(SHIMMY_KEY_RETURN); /* Install */
    g_ws.wait_at = n;
    g_ws.events[n++] = ws_motion(g_ws.link.x + g_ws.link.w / 2, g_ws.link.y + g_ws.link.h / 2);
    g_ws.events[n++] = ws_click(g_ws.link.x + g_ws.link.w / 2, g_ws.link.y + g_ws.link.h / 2);
    g_ws.events[n++] = ws_motion(g_ws.link.x - 10, g_ws.link.y + g_ws.link.h / 2);
    g_ws.events[n++] = ws_key(SHIMMY_KEY_ESCAPE);
    g_ws.count = n;

    g_link_opens = 0;
    shimmy_linux_set_opener(fake_open);
    bool opened = false;
    char err[512];
    err[0] = '\0';
    int rc = shimmy_linux_session_run(&k_link_desc, &g_ws_backend, &opened, err, sizeof err);
    shimmy_linux_set_opener(NULL);

    check(rc == 0 && opened, "the wizard session ran to its end");
    check(g_ws.finish_seen, "the session presented a Finish frame with the support link");
    check(g_ws.next == g_ws.count, "every scripted event was delivered");
    check(g_link_opens == 1, "clicking the support badge asked for a browser once");
    check(!g_link_folder && strcmp(g_link_target, "https://ko-fi.com/moalawi") == 0,
          "the support badge opens the ko-fi page as a web link");
    check(g_ws.hand_on == 1 && g_ws.hand_off == 1,
          "the pointer turns into a hand over the badge and back to the arrow off it");
    check(g_ws.closes == 1, "the session closed its window once");

    shimmy_fs_remove_tree(data_home, NULL, 0);
    unsetenv("XDG_DATA_HOME");
}

/* Another client that closes or never reads its end must cost neither the process nor the window. */
static void test_clipboard_pipe(void)
{
    int fds[2];
    char got[16] = {0};
    check(pipe(fds) == 0, "pipe for a good reader");
    check(shimmy_linux_write_pipe(fds[1], "hello", 5, 50) && read(fds[0], got, sizeof got) == 5 &&
              strcmp(got, "hello") == 0,
          "a small text goes out whole");
    close(fds[0]);
    check(!shimmy_linux_write_pipe(fds[1], "hello", 5, 50), "a closed reader fails without a signal");
    close(fds[1]);

    size_t size = 1u << 20;
    char *big = (char *)calloc(size, 1);
    check(big && pipe(fds) == 0, "pipe for a stalled reader");
    if (big)
        check(!shimmy_linux_write_pipe(fds[1], big, size, 50), "a stalled reader times out");
    close(fds[0]);
    close(fds[1]);
    free(big);
}

int main(void)
{
    isolate_display_env();

    test_core_starts_without_libx11();
    test_default_order();
    test_wayland_first_never_touches_x11();
    test_fallback_when_wayland_open_fails();
    test_fallback_when_wayland_acquire_fails();
    test_clean_error_when_both_absent();
    test_no_fallback_after_window_opened();
    test_real_wayland_fails_cleanly();
    test_default_wayland_then_x11();
    test_x11_missing_library();
    test_x11_missing_symbol();
    test_x11_real_dlopen();
    test_portal_helpers();
    test_clipboard_pipe();
    test_session_support_link();

    rmdir(g_tmp);

    if (g_failures) {
        fprintf(stderr, "%d backend checks failed\n", g_failures);
        return 1;
    }
    puts("shimmy_linux_backend tests passed.");
    return 0;
}
