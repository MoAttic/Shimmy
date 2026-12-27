/* SPDX-License-Identifier: MIT */
/* The real Wayland and X11 backends on a machine with no display, libX11.so.6 opened with dlopen, and
 * the clipboard pipe to another program. */

#include "shimmy/linux_backend.h"
#include "shimmy/desktop.h"
#include "shimmy/render.h"
#include "shimmy/shimmy.h"
#include "shimmy/wizard.h"
#include "shimmy_fs.h"
#include "shimmy_linux_internal.h"
#include "must_format.h"
#include "must_alloc.h"

#include <dlfcn.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int g_failures;

static void check(bool cond, const char *msg)
{
    if (!cond) {
        (void)fprintf(stderr, "FAIL: %s\n", msg);
        g_failures++;
    }
}

static bool no_shortcuts(const ShimmyGameDescriptor *desc, const char *dir, const char *bin, const char *icon,
                         bool desktop, bool menu, char *err, size_t err_cap, void *userdata)
{
    (void)desc;
    (void)dir;
    (void)bin;
    (void)icon;
    (void)desktop;
    (void)menu;
    (void)err;
    (void)err_cap;
    (void)userdata;
    return true;
}

static const ShimmyGameDescriptor k_desc = {
    .id = "displaytest",
    .title = "Display Test",
    .version = "1.0.0",
    .register_shortcuts = no_shortcuts,
};

/* True when libX11.so.6 is mapped into this process right now. */
static bool libx11_mapped(void)
{
    void *h = dlopen(SHIMMY_LINUX_X11_SONAME, RTLD_NOW | RTLD_NOLOAD);
    if (h) {
        dlclose(h);
    }
    return h != NULL;
}

static void test_core_starts_without_libx11(void)
{
    check(!libx11_mapped(), "libX11 is not mapped before the X11 backend is acquired");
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
    if (g_failures) {
        (void)fprintf(stderr, "default error was:\n%s\n", err);
    }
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
        (void)fprintf(stderr, "x11 acquire said: %s\n", err);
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
    if (big) {
        check(!shimmy_linux_write_pipe(fds[1], big, size, 50), "a stalled reader times out");
    }
    close(fds[0]);
    close(fds[1]);
    free(big);
}

/* ---- the built in folder picker, which opens when no desktop portal answers ---- */

struct ShimmyLinuxWindow {
    ShimmyLinuxEventFn on_event;
    void *userdata;
};

/* The picker darkens the corner of the window. The events after picker_at wait for that. */
static ShimmyLinuxEvent g_events[8];
static int g_event_count;
static int g_event_next;
static int g_picker_at;
static bool g_picker_seen;
static int g_corner = -1;

static ShimmyLinuxWindow *script_open(const ShimmyLinuxWindowConfig *cfg, char *err, size_t cap)
{
    ShimmyLinuxWindow *w = (ShimmyLinuxWindow *)must_zalloc(sizeof *w);
    if (!w) {
        must_format(err, cap, "out of memory");
        return NULL;
    }
    w->on_event = cfg->on_event;
    w->userdata = cfg->userdata;
    return w;
}

static int script_wait_fd(ShimmyLinuxWindow *w)
{
    (void)w;
    return -1;
}

static ShimmyLinuxWait script_prepare(ShimmyLinuxWindow *w)
{
    (void)w;
    return SHIMMY_WAIT_READY;
}

static bool script_dispatch(ShimmyLinuxWindow *w)
{
    static const ShimmyLinuxEvent close_event = {.type = SHIMMY_LEV_CLOSE};
    if (g_event_next == g_event_count) {
        w->on_event(w->userdata, &close_event);
    } else if (g_event_next < g_picker_at || g_picker_seen) {
        w->on_event(w->userdata, &g_events[g_event_next++]);
    }
    return true;
}

static bool script_present(ShimmyLinuxWindow *w, const uint8_t *rgba, int width, int height)
{
    (void)w;
    const uint8_t *corner = rgba + ((size_t)width * (size_t)height - 1) * 4u;
    int light = corner[0] + corner[1] + corner[2];
    if (g_corner < 0) {
        g_corner = light;
    } else if (light < g_corner / 2) {
        g_picker_seen = true;
    }
    return true;
}

static void script_close(ShimmyLinuxWindow *w)
{
    free(w);
}

static const ShimmyLinuxBackend k_script = {
    .name = "script",
    .open = script_open,
    .wait_fd = script_wait_fd,
    .prepare_wait = script_prepare,
    .dispatch = script_dispatch,
    .present = script_present,
    .close = script_close,
};

static void script_key(ShimmyLinuxKey key)
{
    g_events[g_event_count++] = (ShimmyLinuxEvent){.type = SHIMMY_LEV_KEY, .key = key};
}

static void folder(char *out, size_t cap, const char *base, const char *leaf)
{
    check(shimmy_fs_join(out, cap, base, leaf) && shimmy_desktop_mkdir_p(out, NULL, 0), "a folder for the picker");
}

/* The list holds "..", then the folders and folder links by name. Two steps down is the first folder. */
static void test_folder_picker(const char *scratch)
{
    char base[1024];
    char path[1100];
    shimmy_fs_remove_tree(scratch, NULL, 0);
    folder(base, sizeof base, scratch, "base");
    folder(path, sizeof path, base, ".hidden");
    folder(path, sizeof path, base, "bbb");
    check(shimmy_fs_join(path, sizeof path, base, "aaa-file") && shimmy_fs_write(path, "x", 1, NULL, 0),
          "a file for the picker");
    folder(path, sizeof path, scratch, "target");
    char link[1100];
    check(shimmy_fs_join(link, sizeof link, base, "aab-link") && symlink(path, link) == 0, "a link for the picker");
    setenv("XDG_DATA_HOME", base, 1);
    setenv("HOME", scratch, 1);

    ShimmyWizardState ref;
    shimmy_wizard_init(&ref, &k_desc);
    ref.step = SHIMMY_STEP_OPTIONS;
    uint8_t *rgba = (uint8_t *)must_zalloc((size_t)SHIMMY_DEFAULT_WIDTH * SHIMMY_DEFAULT_HEIGHT * 4u);
    ShimmyRenderContext *rctx = shimmy_render_create(NULL, 0);
    ShimmyRenderLayout layout;
    memset(&layout, 0, sizeof layout);
    check(shimmy_render_wizard(rctx, &ref, NULL, rgba, SHIMMY_DEFAULT_WIDTH, SHIMMY_DEFAULT_HEIGHT, &layout),
          "the options page renders");
    shimmy_render_destroy(rctx);
    free(rgba);
    shimmy_wizard_destroy(&ref);
    ShimmyLinuxEvent click = {.type = SHIMMY_LEV_POINTER_BUTTON, .button = SHIMMY_BUTTON_PRIMARY};
    for (size_t i = 0; i < layout.region_count; ++i) {
        if (layout.regions[i].id == SHIMMY_CTRL_BROWSE_DIR) {
            click.x = layout.regions[i].rect.x + 5;
            click.y = layout.regions[i].rect.y + 5;
        }
    }
    check(click.x > 0, "the options page has a browse button");

    script_key(SHIMMY_KEY_RETURN); /* Install Options */
    g_events[g_event_count++] = click;
    g_picker_at = g_event_count;
    script_key(SHIMMY_KEY_DOWN);
    script_key(SHIMMY_KEY_DOWN);
    script_key(SHIMMY_KEY_RETURN); /* takes the link */
    script_key(SHIMMY_KEY_RETURN); /* Install */
    bool opened = false;
    char err[512];
    err[0] = '\0';
    int rc = shimmy_linux_session_run(&k_desc, &k_script, &opened, err, sizeof err);
    check(rc == 0 && opened && g_picker_seen, "the picker opened without a portal");
    char version[32];
    check(shimmy_read_version_file(path, version, sizeof version) && strcmp(version, "1.0.0") == 0,
          "the game went through the picked link, past the hidden folder and the file");
    shimmy_fs_remove_tree(scratch, NULL, 0);
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        (void)fprintf(stderr, "usage: integration_display <scratch folder>\n");
        return 2;
    }
    /* A Wayland socket and a session bus that do not exist, and no X11 display. */
    setenv("XDG_RUNTIME_DIR", "/nonexistent", 1);
    setenv("DBUS_SESSION_BUS_ADDRESS", "unix:path=/nonexistent/bus", 1);
    setenv("WAYLAND_DISPLAY", "shimmy-test-absent", 1);
    unsetenv("WAYLAND_SOCKET");
    unsetenv("DISPLAY");

    test_core_starts_without_libx11();
    test_real_wayland_fails_cleanly();
    test_default_wayland_then_x11();
    test_x11_missing_library();
    test_x11_missing_symbol();
    test_x11_real_dlopen();
    test_clipboard_pipe();
    test_folder_picker(argv[1]);

    if (g_failures) {
        (void)fprintf(stderr, "%d display checks failed\n", g_failures);
        return 1;
    }
    puts("integration_display passed.");
    return 0;
}
