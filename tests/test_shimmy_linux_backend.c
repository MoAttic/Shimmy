/* SPDX-License-Identifier: MIT */
/* Linux display backend selection: Wayland always first, the optional X11 plugin second and
 * only after Wayland fails, a clean error naming every cause when both are absent. */
#define _POSIX_C_SOURCE 200809L

#include "shimmy/linux_backend.h"
#include "shimmy/render.h"
#include "shimmy/shimmy.h"
#include "shimmy_portal.h"

#include <dlfcn.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef SHIMMY_LINUX_X11_PLUGIN
#error "SHIMMY_LINUX_X11_PLUGIN must be defined by the build"
#endif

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
    {SHIMMY_LINUX_BACKEND_ABI, "wayland", open0, fake_wait_fd, fake_prepare, fake_dispatch, fake_present, NULL, NULL,
     fake_close, NULL},
    {SHIMMY_LINUX_BACKEND_ABI, "x11", open1, fake_wait_fd, fake_prepare, fake_dispatch, fake_present, NULL, NULL,
     fake_close, NULL},
};

static const ShimmyLinuxBackend *fake_acquire(void *ctx, char *err, size_t cap)
{
    int idx = (int)(intptr_t)ctx;
    g_spec[idx].acquires++;
    if (!g_spec[idx].name) {
        snprintf(err, cap, "plugin not found at /nowhere/%s", SHIMMY_LINUX_X11_PLUGIN_FILE);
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
    check(wl && wl->abi == SHIMMY_LINUX_BACKEND_ABI && strcmp(wl->name, "wayland") == 0,
          "wayland backend is built into the core");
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
    check(g_spec[1].acquires == 0, "x11 plugin is never acquired when wayland opens");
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
    check(g_spec[1].acquires == 1 && g_spec[1].presents >= 1 && g_spec[1].closes == 1, "x11 plugin ran the wizard");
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
    const char *x = strstr(err, "x11: plugin not found at /nowhere/shimmy_backend_x11.so");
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

typedef struct {
    ShimmyLinuxPlugin plugin;
    const char *path;
    const char *want;
} PluginCtx;

static const ShimmyLinuxBackend *plugin_acquire(void *ctx, char *err, size_t cap)
{
    PluginCtx *pc = (PluginCtx *)ctx;
    const char *paths[1] = {pc->path};
    return shimmy_linux_plugin_load(&pc->plugin, paths, 1, pc->want, err, cap);
}

static void plugin_keep(void *ctx)
{
    (void)ctx;
}

static void test_real_wayland_then_dlopen_plugin(const char *fake_plugin)
{
    ShimmyLinuxBackendCandidate c[SHIMMY_LINUX_MAX_CANDIDATES];
    check(shimmy_linux_default_candidates(c, SHIMMY_LINUX_MAX_CANDIDATES) == 2, "default candidates");
    PluginCtx pc;
    memset(&pc, 0, sizeof pc);
    pc.path = fake_plugin;
    pc.want = "fake";
    c[1].name = "x11";
    c[1].acquire = plugin_acquire;
    c[1].release = plugin_keep;
    c[1].ctx = &pc;

    char chosen[32];
    char err[1024];
    int rc = shimmy_linux_run_with(&k_desc, c, 2, chosen, sizeof chosen, err, sizeof err);
    check(rc == 0, "real wayland failure falls back to the dlopen plugin");
    check(strcmp(chosen, "x11") == 0, "the plugin candidate ran");
    check(pc.plugin.handle != NULL, "plugin stays loaded until released");
    if (pc.plugin.handle) {
        void *sym = dlsym(pc.plugin.handle, "test_fake_backend_stats");
        check(sym != NULL, "fake plugin exports its stats");
        if (sym) {
            void (*stats)(int out[6]);
            memcpy(&stats, &sym, sizeof stats);
            int s[6];
            stats(s);
            check(s[0] == 1, "plugin window opened once");
            check(s[1] >= 1, "plugin presented a frame");
            check(s[3] == 1, "plugin window closed once");
            check(s[4] == SHIMMY_DEFAULT_WIDTH && s[5] == SHIMMY_DEFAULT_HEIGHT, "plugin frame is 860x560");
        }
    }
    shimmy_linux_plugin_unload(&pc.plugin);
    check(pc.plugin.handle == NULL, "unload clears the handle");
}

static void test_plugin_loader_errors(const char *fake_plugin)
{
    ShimmyLinuxPlugin pl;
    char err[1024];

    const char *missing[2] = {"relative/ignored.so", "/nonexistent/shimmy_backend_x11.so"};
    check(shimmy_linux_plugin_load(&pl, missing, 2, "x11", err, sizeof err) == NULL, "missing plugin answers NULL");
    check(strstr(err, "plugin not found at /nonexistent/shimmy_backend_x11.so") != NULL, "missing plugin names path");
    check(strstr(err, "relative") == NULL, "relative paths are never searched");

    char garbage[512];
    snprintf(garbage, sizeof garbage, "%s/broken_backend.so", g_tmp);
    FILE *f = fopen(garbage, "wb");
    check(f != NULL, "write garbage plugin");
    if (f) {
        fputs("not an ELF object\n", f);
        fclose(f);
    }
    const char *broken[2] = {garbage, fake_plugin};
    check(shimmy_linux_plugin_load(&pl, broken, 2, "fake", err, sizeof err) == NULL,
          "a broken plugin stops the search");
    check(strstr(err, "failed to load") != NULL && strstr(err, garbage) != NULL, "broken plugin names its path");

    const char *fake[1] = {fake_plugin};
    check(shimmy_linux_plugin_load(&pl, fake, 1, "x11", err, sizeof err) == NULL, "wrong backend name is refused");
    check(strstr(err, "serves backend fake instead of x11") != NULL, "wrong name names both");

    const ShimmyLinuxBackend *be = shimmy_linux_plugin_load(&pl, fake, 1, "fake", err, sizeof err);
    check(be != NULL && strcmp(be->name, "fake") == 0, "fake plugin loads by path");
    check(strcmp(pl.path, fake_plugin) == 0, "loaded path is recorded");
    shimmy_linux_plugin_unload(&pl);
}

static void test_default_both_absent(void)
{
    ShimmyLinuxBackendCandidate c[SHIMMY_LINUX_MAX_CANDIDATES];
    size_t n = shimmy_linux_default_candidates(c, SHIMMY_LINUX_MAX_CANDIDATES);
    char chosen[32];
    char err[2304];
    int rc = shimmy_linux_run_with(&k_desc, c, n, chosen, sizeof chosen, err, sizeof err);
    check(rc == 1, "default order with no display answers 1");
    const char *wl = strstr(err, "wayland: cannot connect to compositor socket shimmy-test-absent");
    check(wl != NULL, "default error carries the wayland cause");
#if SHIMMY_LINUX_X11_PLUGIN
    const char *x = strstr(err, "x11: cannot open X display (DISPLAY is unset)");
    check(x != NULL, "real x11 plugin is found beside the executable and reports no display");
#else
    const char *x = strstr(err, "x11: plugin support is off in this build (SHIMMY_LINUX_X11_PLUGIN=OFF)");
    check(x != NULL, "a build without the plugin says so");
#endif
    check(wl && x && wl < x, "default error lists wayland before x11");
#if SHIMMY_LINUX_X11_PLUGIN
    check(strstr(err, "Fix: run inside a Wayland session, or an X11 session with shimmy_backend_x11.so") != NULL,
          "default error names both cures");
#else
    check(strstr(err, "Fix: run inside a Wayland session.") != NULL && strstr(err, "X11 session") == NULL,
          "a Wayland only build names only the Wayland cure");
#endif
    if (g_failures)
        fprintf(stderr, "default error was:\n%s\n", err);
}

static void test_real_x11_plugin(const char *x11_plugin)
{
#if SHIMMY_LINUX_X11_PLUGIN
    ShimmyLinuxPlugin pl;
    char err[1024];
    const char *paths[1] = {x11_plugin};
    const ShimmyLinuxBackend *be = shimmy_linux_plugin_load(&pl, paths, 1, "x11", err, sizeof err);
    check(be != NULL, "real x11 plugin loads with dlopen");
    if (be) {
        check(be->abi == SHIMMY_LINUX_BACKEND_ABI, "x11 plugin speaks the backend ABI");
        check(be->begin_move == NULL, "x11 leaves window moves to the window manager");
        check(be->parent_handle != NULL, "x11 serves a portal parent handle");
        ShimmyLinuxWindowConfig cfg = {"t", "t", 10, 10, NULL, NULL};
        ShimmyLinuxWindow *w = be->open(&cfg, err, sizeof err);
        check(w == NULL && strstr(err, "DISPLAY is unset") != NULL, "x11 open fails cleanly without DISPLAY");
    }
    shimmy_linux_plugin_unload(&pl);
#else
    check(x11_plugin == NULL, "no x11 plugin is passed when the plugin is off");
#endif
}

static void test_portal_helpers(void)
{
    char out[256];
    check(shimmy_portal_uri_to_path("file:///home/a%20b/rom.z64", out, sizeof out) &&
              strcmp(out, "/home/a b/rom.z64") == 0,
          "file URI decodes escapes");
    check(shimmy_portal_uri_to_path("file://localhost/srv/x", out, sizeof out) && strcmp(out, "/srv/x") == 0,
          "localhost file URI decodes");
    check(!shimmy_portal_uri_to_path("https://example.lan/x", out, sizeof out), "non file URI is refused");
    check(!shimmy_portal_uri_to_path("file:///bad%2", out, sizeof out), "short escape is refused");
    check(!shimmy_portal_uri_to_path("file:///nul%00x", out, sizeof out), "NUL escape is refused");
    check(!shimmy_portal_uri_to_path("file:///long/path", out, 6), "small output is refused");
    check(shimmy_portal_request_path(":1.42", "shimmy7_1", out, sizeof out) &&
              strcmp(out, "/org/freedesktop/portal/desktop/request/1_42/shimmy7_1") == 0,
          "request path follows the portal rule");
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: test_shimmy_linux_backend <fake plugin> [x11 plugin]\n");
        return 2;
    }
    const char *fake_plugin = argv[1];
    const char *x11_plugin = (argc >= 3) ? argv[2] : NULL;
    isolate_display_env();

    test_default_order();
    test_wayland_first_never_touches_x11();
    test_fallback_when_wayland_open_fails();
    test_fallback_when_wayland_acquire_fails();
    test_clean_error_when_both_absent();
    test_no_fallback_after_window_opened();
    test_real_wayland_fails_cleanly();
    test_real_wayland_then_dlopen_plugin(fake_plugin);
    test_plugin_loader_errors(fake_plugin);
    test_default_both_absent();
    test_real_x11_plugin(x11_plugin);
    test_portal_helpers();

    char garbage[512];
    snprintf(garbage, sizeof garbage, "%s/broken_backend.so", g_tmp);
    unlink(garbage);
    rmdir(g_tmp);

    if (g_failures) {
        fprintf(stderr, "%d backend checks failed\n", g_failures);
        return 1;
    }
    puts("shimmy_linux_backend tests passed.");
    return 0;
}
