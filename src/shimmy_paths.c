/* SPDX-License-Identifier: MIT */
#include "shimmy/paths.h"
#include "shimmy/desktop.h"
#include "shimmy_fs.h"
#include "shimmy_format.h"
#include "host/shimmy_host_env.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

#if defined(_WIN32)
/** The longest wide path of the running program. */
enum { MODULE_PATH_CHARS = MAX_PATH * 4 };
#endif

/** Copies a cause into err when the caller gave a buffer. */
static void set_err(char *err, size_t cap, const char *msg)
{
    if (err && cap) {
        shimmy_format_clip(err, cap, "%s", msg);
    }
}

/** Tells whether s holds any text. */
static bool has_text(const char *s)
{
    return s && s[0];
}

const char *shimmy_install_mode_name(ShimmyInstallMode mode)
{
    return mode == SHIMMY_INSTALL_PORTABLE ? "Portable" : "Standard";
}

ShimmyInstallMode shimmy_paths_detect_mode(const char *install_dir)
{
    char marker[SHIMMY_PATHS_MAX];
    if (!has_text(install_dir) || !shimmy_fs_join(marker, sizeof marker, install_dir, SHIMMY_PORTABLE_MARKER)) {
        return SHIMMY_INSTALL_STANDARD;
    }
    if (shimmy_fs_exists(marker) && !shimmy_fs_is_dir(marker)) {
        return SHIMMY_INSTALL_PORTABLE;
    }
    return SHIMMY_INSTALL_STANDARD;
}

void shimmy_paths_env_current(ShimmyPathEnv *env)
{
    if (!env) {
        return;
    }
    memset(env, 0, sizeof *env);
    env->launcher_data = shimmy_host_env("RECOMPLAUNCHER_DATA");
    env->launcher = shimmy_host_env("RECOMPLAUNCHER");
#if defined(_WIN32)
    env->local_app_data = shimmy_host_env("LOCALAPPDATA");
#else
    env->home = shimmy_host_env("HOME");
    env->xdg_data_home = shimmy_host_env("XDG_DATA_HOME");
    env->xdg_state_home = shimmy_host_env("XDG_STATE_HOME");
#endif
}

#if !defined(_WIN32)
/** XDG base directories must be absolute. A relative value is ignored per the specification. */
static bool xdg_base(const char *xdg, const char *home, const char *home_rel, char *out, size_t cap)
{
    if (has_text(xdg) && xdg[0] == '/') {
        if (!shimmy_format(out, cap, "%s", xdg)) {
            return false;
        }
        shimmy_fs_strip_seps(out);
        return true;
    }
    if (!has_text(home)) {
        return false;
    }
    return shimmy_fs_join(out, cap, home, home_rel);
}
#endif

bool shimmy_launcher_managed_value(const char *value)
{
    return has_text(value) && strcmp(value, "0") != 0;
}

bool shimmy_launcher_managed_with(const ShimmyPathEnv *env)
{
    return env && shimmy_launcher_managed_value(env->launcher);
}

bool shimmy_launcher_managed(void)
{
    return shimmy_launcher_managed_value(shimmy_host_env("RECOMPLAUNCHER"));
}

/** Sets user_dir to root with trailing separators stripped and crash_dir beneath it. */
static bool explicit_root(const char *root, ShimmyPaths *out, char *err, size_t err_cap)
{
    int n = snprintf(out->user_dir, sizeof out->user_dir, "%s", root);
    if (n < 0 || (size_t)n >= sizeof out->user_dir) {
        out->user_dir[0] = '\0';
        set_err(err, err_cap, "paths: user folder path is too long");
        return false;
    }
    shimmy_fs_strip_seps(out->user_dir);
    if (!shimmy_fs_join(out->crash_dir, sizeof out->crash_dir, out->user_dir, SHIMMY_CRASH_DIR_NAME)) {
        set_err(err, err_cap, "paths: user folder path is too long");
        return false;
    }
    return true;
}

bool shimmy_paths_resolve_with(const ShimmyGameDescriptor *desc,
                               const char *install_dir,
                               const ShimmyPathEnv *env,
                               ShimmyPaths *out,
                               char *err,
                               size_t err_cap)
{
    return shimmy_paths_resolve_user_with(desc, install_dir, NULL, env, out, err, err_cap);
}

/** Puts the user folder beside the game, as Portable mode does. */
static bool portable_root(ShimmyPaths *out, char *err, size_t err_cap)
{
    if (!shimmy_fs_join(out->user_dir, sizeof out->user_dir, out->install_dir, SHIMMY_PORTABLE_USER_DIR) ||
        !shimmy_fs_join(out->crash_dir, sizeof out->crash_dir, out->user_dir, SHIMMY_CRASH_DIR_NAME)) {
        set_err(err, err_cap, "paths: portable folder path is too long");
        return false;
    }
    return true;
}

/** Puts the user folder under the per user data folder of the system. */
static bool system_root(const char *id, const ShimmyPathEnv *env, ShimmyPaths *out, char *err, size_t err_cap)
{
#if defined(_WIN32)
    const char *data_base = env->local_app_data;
    if (!has_text(data_base)) {
        set_err(err, err_cap, "paths: LOCALAPPDATA is not set");
        return false;
    }
#else
    char data_base[SHIMMY_PATHS_MAX];
    if (!xdg_base(env->xdg_data_home, env->home, ".local/share", data_base, sizeof data_base)) {
        set_err(err, err_cap, "paths: neither HOME nor an absolute XDG_DATA_HOME folder is set");
        return false;
    }
#endif
    if (!shimmy_fs_join(out->user_dir, sizeof out->user_dir, data_base, id) ||
        !shimmy_fs_join(out->crash_dir, sizeof out->crash_dir, out->user_dir, SHIMMY_CRASH_DIR_NAME)) {
        set_err(err, err_cap, "paths: user data path is too long");
        return false;
    }
    return true;
}

bool shimmy_paths_resolve_user_with(const ShimmyGameDescriptor *desc,
                                    const char *install_dir,
                                    const char *user_dir_override,
                                    const ShimmyPathEnv *env,
                                    ShimmyPaths *out,
                                    char *err,
                                    size_t err_cap)
{
    bool named = desc && has_text(desc->id);
    bool given = has_text(install_dir) && env && out;
    if (!named || !given) {
        set_err(err, err_cap, "paths: missing descriptor id, install folder or environment");
        return false;
    }
    memset(out, 0, sizeof *out);
    if (!shimmy_fs_copy_path(out->install_dir, sizeof out->install_dir, install_dir)) {
        set_err(err, err_cap, "paths: install folder path is too long");
        return false;
    }
    shimmy_fs_strip_seps(out->install_dir);
    out->mode = shimmy_paths_detect_mode(out->install_dir);

    if (has_text(user_dir_override)) {
        out->source = SHIMMY_USER_ROOT_OVERRIDE;
        return explicit_root(user_dir_override, out, err, err_cap);
    }
    if (has_text(env->launcher_data)) {
        out->source = SHIMMY_USER_ROOT_LAUNCHER;
        return explicit_root(env->launcher_data, out, err, err_cap);
    }
    if (out->mode == SHIMMY_INSTALL_PORTABLE) {
        out->source = SHIMMY_USER_ROOT_PORTABLE;
        return portable_root(out, err, err_cap);
    }
    return system_root(desc->id, env, out, err, err_cap);
}

bool shimmy_paths_binary_path(char *out, size_t out_cap)
{
    if (!out || out_cap == 0) {
        return false;
    }
#if defined(_WIN32)
    wchar_t w[MODULE_PATH_CHARS];
    DWORD n = GetModuleFileNameW(NULL, w, MODULE_PATH_CHARS);
    if (n == 0 || n >= MODULE_PATH_CHARS) {
        return false;
    }
    return WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)out_cap, NULL, NULL) > 0;
#else
    ssize_t n = readlink("/proc/self/exe", out, out_cap - 1);
    if (n <= 0 || (size_t)n >= out_cap - 1) {
        return false;
    }
    out[n] = '\0';
    return true;
#endif
}

bool shimmy_paths_binary_dir(char *out, size_t out_cap)
{
    if (!shimmy_paths_binary_path(out, out_cap)) {
        return false;
    }
    char *slash = strrchr(out, '/');
#if defined(_WIN32)
    char *bslash = strrchr(out, '\\');
    bool later = bslash && slash && bslash > slash;
    if (!slash || later) {
        slash = bslash;
    }
#endif
    if (!slash) {
        return false;
    }
    if (slash == out) {
        slash[1] = '\0';
    } else {
        *slash = '\0';
    }
    return true;
}

bool shimmy_paths_resolve_user(const ShimmyGameDescriptor *desc,
                               const char *user_dir_override,
                               ShimmyPaths *out,
                               char *err,
                               size_t err_cap)
{
    char dir[SHIMMY_PATHS_MAX];
    if (!shimmy_paths_binary_dir(dir, sizeof dir)) {
        set_err(err, err_cap, "paths: cannot read the running executable path");
        return false;
    }
    ShimmyPathEnv env;
    shimmy_paths_env_current(&env);
    return shimmy_paths_resolve_user_with(desc, dir, user_dir_override, &env, out, err, err_cap);
}

bool shimmy_paths_resolve(const ShimmyGameDescriptor *desc, ShimmyPaths *out, char *err, size_t err_cap)
{
    return shimmy_paths_resolve_user(desc, NULL, out, err, err_cap);
}

bool shimmy_paths_ensure(const ShimmyPaths *paths, char *err, size_t err_cap)
{
    if (!paths) {
        return false;
    }
    return shimmy_desktop_mkdir_p(paths->user_dir, err, err_cap) &&
           shimmy_desktop_mkdir_p(paths->crash_dir, err, err_cap);
}

bool shimmy_paths_write_portable_marker(const char *dir, char *err, size_t err_cap)
{
    char marker[SHIMMY_PATHS_MAX];
    if (!has_text(dir) || !shimmy_fs_join(marker, sizeof marker, dir, SHIMMY_PORTABLE_MARKER)) {
        set_err(err, err_cap, "paths: portable marker path is invalid");
        return false;
    }
    static const char text[] =
        "This file selects Portable mode.\n"
        "Every save, setting and crash report stays in the user folder beside the game.\n"
        "Delete this file to use the Standard per-user folders instead.\n";
    return shimmy_fs_write(marker, text, sizeof text - 1, err, err_cap);
}
