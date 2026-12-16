/* SPDX-License-Identifier: MIT */
/* Linux display backend selection. Wayland is built in and always tried first. The X11
 * plugin is loaded with dlopen only after Wayland could not open a window. */
#define _POSIX_C_SOURCE 200809L

#include "shimmy/linux_backend.h"
#include "shimmy_linux_internal.h"

#include <dlfcn.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#ifndef SHIMMY_LINUX_X11_PLUGIN
#define SHIMMY_LINUX_X11_PLUGIN 0
#endif

static void append_err(char *err, size_t err_cap, const char *line)
{
    if (!err || err_cap == 0)
        return;
    size_t used = strnlen(err, err_cap);
    if (used + 1 >= err_cap)
        return;
    snprintf(err + used, err_cap - used, "%s%s", used ? "\n" : "", line);
}

const ShimmyLinuxBackend *shimmy_linux_plugin_load(ShimmyLinuxPlugin *plugin,
                                                   const char *const *paths,
                                                   size_t path_count,
                                                   const char *want_name,
                                                   char *err,
                                                   size_t err_cap)
{
    memset(plugin, 0, sizeof *plugin);
    char tried[768];
    tried[0] = '\0';
    for (size_t i = 0; i < path_count; ++i) {
        const char *path = paths[i];
        if (!path || path[0] != '/')
            continue;
        if (access(path, F_OK) != 0) {
            size_t used = strlen(tried);
            snprintf(tried + used, sizeof tried - used, "%s%.360s", used ? ", " : "", path);
            continue;
        }
        void *h = dlopen(path, RTLD_NOW | RTLD_LOCAL);
        if (!h) {
            const char *e = dlerror();
            snprintf(err, err_cap, "plugin %.480s failed to load: %.480s", path, e ? e : "unknown dlopen error");
            return NULL;
        }
        void *sym = dlsym(h, SHIMMY_LINUX_BACKEND_ENTRY);
        if (!sym) {
            snprintf(err, err_cap, "plugin %.480s lacks the %s symbol", path, SHIMMY_LINUX_BACKEND_ENTRY);
            dlclose(h);
            return NULL;
        }
        ShimmyLinuxBackendEntryFn entry;
        memcpy(&entry, &sym, sizeof entry);
        const ShimmyLinuxBackend *be = entry(SHIMMY_LINUX_BACKEND_ABI);
        if (!be || be->abi != SHIMMY_LINUX_BACKEND_ABI || !be->open || !be->wait_fd || !be->prepare_wait ||
            !be->dispatch || !be->present || !be->close) {
            snprintf(err, err_cap, "plugin %.480s does not speak backend ABI %u", path, SHIMMY_LINUX_BACKEND_ABI);
            dlclose(h);
            return NULL;
        }
        if (want_name && (!be->name || strcmp(be->name, want_name) != 0)) {
            snprintf(err, err_cap, "plugin %.480s serves backend %.64s instead of %.64s", path, be->name ? be->name : "(none)",
                     want_name);
            dlclose(h);
            return NULL;
        }
        plugin->handle = h;
        snprintf(plugin->path, sizeof plugin->path, "%s", path);
        return be;
    }
    snprintf(err, err_cap, "plugin not found at %s", tried[0] ? tried : "(no path)");
    return NULL;
}

void shimmy_linux_plugin_unload(ShimmyLinuxPlugin *plugin)
{
    if (plugin && plugin->handle) {
        dlclose(plugin->handle);
        plugin->handle = NULL;
    }
}

static const ShimmyLinuxBackend *acquire_wayland(void *ctx, char *err, size_t err_cap)
{
    (void)ctx;
    (void)err;
    (void)err_cap;
    return shimmy_linux_wayland_backend();
}

static void release_nothing(void *ctx)
{
    (void)ctx;
}

#if SHIMMY_LINUX_X11_PLUGIN
static ShimmyLinuxPlugin g_x11_plugin;

/* The plugin ships beside the executable, in the installer directory of a .run bundle. */
static bool plugin_path_beside_exe(const char *file, char *out, size_t cap)
{
    char exe[1024];
    ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1);
    if (n <= 0)
        return false;
    exe[n] = '\0';
    char *slash = strrchr(exe, '/');
    if (!slash)
        return false;
    *slash = '\0';
    int w = snprintf(out, cap, "%s/%s", exe[0] ? exe : "", file);
    return w > 0 && (size_t)w < cap;
}

static const ShimmyLinuxBackend *acquire_x11(void *ctx, char *err, size_t err_cap)
{
    (void)ctx;
    char path[1024];
    if (!plugin_path_beside_exe(SHIMMY_LINUX_X11_PLUGIN_FILE, path, sizeof path)) {
        snprintf(err, err_cap, "cannot read /proc/self/exe to find %s. Fix: run under Wayland",
                 SHIMMY_LINUX_X11_PLUGIN_FILE);
        return NULL;
    }
    const char *paths[1] = {path};
    char cause[1024];
    cause[0] = '\0';
    const ShimmyLinuxBackend *be = shimmy_linux_plugin_load(&g_x11_plugin, paths, 1, "x11", cause, sizeof cause);
    if (!be)
        snprintf(err, err_cap, "%s. Fix: ship %s with libX11 beside the installer or run under Wayland", cause,
                 SHIMMY_LINUX_X11_PLUGIN_FILE);
    return be;
}

static void release_x11(void *ctx)
{
    (void)ctx;
    shimmy_linux_plugin_unload(&g_x11_plugin);
}

static const char k_no_backend_fix[] =
    "Fix: run inside a Wayland session, or an X11 session with " SHIMMY_LINUX_X11_PLUGIN_FILE
    " and libX11 beside the installer.";
#else
static const ShimmyLinuxBackend *acquire_x11(void *ctx, char *err, size_t err_cap)
{
    (void)ctx;
    snprintf(err, err_cap, "plugin support is off in this build (SHIMMY_LINUX_X11_PLUGIN=OFF)");
    return NULL;
}

static const char k_no_backend_fix[] = "Fix: run inside a Wayland session.";

static void release_x11(void *ctx)
{
    (void)ctx;
}
#endif

size_t shimmy_linux_default_candidates(ShimmyLinuxBackendCandidate *out, size_t out_cap)
{
    if (!out || out_cap < 2)
        return 0;
    out[0].name = "wayland";
    out[0].acquire = acquire_wayland;
    out[0].release = release_nothing;
    out[0].ctx = NULL;
    out[1].name = "x11";
    out[1].acquire = acquire_x11;
    out[1].release = release_x11;
    out[1].ctx = NULL;
    return 2;
}

static int run_wizard_session(void *ctx, const ShimmyLinuxBackend *be, bool *opened, char *err, size_t err_cap)
{
    return shimmy_linux_session_run((const ShimmyGameDescriptor *)ctx, be, opened, err, err_cap);
}

int shimmy_linux_run_with(const ShimmyGameDescriptor *desc,
                          const ShimmyLinuxBackendCandidate *candidates,
                          size_t candidate_count,
                          char *chosen,
                          size_t chosen_cap,
                          char *err,
                          size_t err_cap)
{
    return shimmy_linux_run_candidates(candidates, candidate_count, run_wizard_session, (void *)desc, chosen,
                                       chosen_cap, err, err_cap);
}

int shimmy_linux_run_candidates(const ShimmyLinuxBackendCandidate *candidates,
                                size_t candidate_count,
                                ShimmyLinuxSessionFn run,
                                void *ctx,
                                char *chosen,
                                size_t chosen_cap,
                                char *err,
                                size_t err_cap)
{
    if (chosen && chosen_cap)
        chosen[0] = '\0';
    if (err && err_cap)
        err[0] = '\0';
    char causes[2048];
    causes[0] = '\0';

    for (size_t i = 0; i < candidate_count; ++i) {
        const ShimmyLinuxBackendCandidate *c = &candidates[i];
        char cause[1024];
        char line[1100];
        cause[0] = '\0';
        const ShimmyLinuxBackend *be = c->acquire(c->ctx, cause, sizeof cause);
        if (!be) {
            snprintf(line, sizeof line, "%s: %s", c->name, cause[0] ? cause : "unavailable");
            append_err(causes, sizeof causes, line);
            continue;
        }
        bool opened = false;
        int rc = run(ctx, be, &opened, cause, sizeof cause);
        c->release(c->ctx);
        if (!opened) {
            snprintf(line, sizeof line, "%s: %s", c->name, cause[0] ? cause : "window did not open");
            append_err(causes, sizeof causes, line);
            continue;
        }
        if (causes[0])
            fprintf(stderr, "shimmy: using the %s backend after:\n%s\n", c->name, causes);
        if (chosen && chosen_cap)
            snprintf(chosen, chosen_cap, "%s", c->name);
        if (rc != 0 && err && err_cap)
            snprintf(err, err_cap, "%s: %s", c->name, cause);
        return rc;
    }

    if (err && err_cap)
        snprintf(err, err_cap, "no display backend could start.\n%s\n%s", causes[0] ? causes : "no backend is configured",
                 k_no_backend_fix);
    return 1;
}

int shimmy_run_gui(const ShimmyGameDescriptor *desc)
{
    if (!desc)
        return 1;
    ShimmyLinuxBackendCandidate cands[SHIMMY_LINUX_MAX_CANDIDATES];
    size_t n = shimmy_linux_default_candidates(cands, SHIMMY_LINUX_MAX_CANDIDATES);
    char err[2304];
    int rc = shimmy_linux_run_with(desc, cands, n, NULL, 0, err, sizeof err);
    if (rc != 0 && err[0])
        fprintf(stderr, "shimmy: %s\n", err);
    return rc;
}
