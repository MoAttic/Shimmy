/* SPDX-License-Identifier: MIT */
/* Uninstaller engine and command line. The dialog lives in shimmy_uninstall_ui.c. */
#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "shimmy/uninstall.h"
#include "shimmy/desktop.h"
#include "shimmy/paths.h"
#include "shimmy_fs.h"
#include "shimmy_uninstall_ui.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shlobj.h>
#else
#include <unistd.h>
#endif

static void set_err(char *err, size_t cap, const char *msg)
{
    if (err && cap)
        snprintf(err, cap, "%s", msg);
}

static bool has_text(const char *s)
{
    return s && s[0];
}

const char *shimmy_uninstall_choice_name(ShimmyUninstallChoice choice)
{
    return choice == SHIMMY_UNINSTALL_REMOVE_EVERYTHING ? "Remove Everything" : "Keep User Data";
}

/* ---- plan ---- */

static bool add_item(ShimmyUninstallPlan *p, ShimmyUninstallAction action, ShimmyUninstallItemKind kind,
                     const char *path)
{
    if (p->item_count >= SHIMMY_UNINSTALL_MAX_ITEMS || !has_text(path))
        return false;
    ShimmyUninstallItem *it = &p->items[p->item_count++];
    it->action = action;
    it->kind = kind;
    snprintf(it->path, sizeof it->path, "%s", path);
    return true;
}

static void add_preserved(ShimmyUninstallPlan *p, const char *rel)
{
    if (!has_text(rel) || p->preserved_count >= SHIMMY_UNINSTALL_MAX_PRESERVED)
        return;
    char *dst = p->preserved[p->preserved_count];
    size_t n = 0;
    while (*rel == '/' || *rel == '\\')
        ++rel;
    for (; *rel && n + 1 < sizeof p->preserved[0]; ++rel)
        dst[n++] = (*rel == '\\') ? '/' : *rel;
    while (n > 0 && dst[n - 1] == '/')
        --n;
    dst[n] = '\0';
    if (n == 0 || strcmp(dst, ".") == 0 || strstr(dst, "..") != NULL)
        return;
    p->preserved_count++;
}

static bool same_path(const char *a, const char *b)
{
    if (!has_text(a) || !has_text(b))
        return false;
    char ca[SHIMMY_PATHS_MAX];
    char cb[SHIMMY_PATHS_MAX];
    snprintf(ca, sizeof ca, "%s", a);
    snprintf(cb, sizeof cb, "%s", b);
    shimmy_fs_strip_seps(ca);
    shimmy_fs_strip_seps(cb);
#if defined(_WIN32)
    return _stricmp(ca, cb) == 0;
#else
    return strcmp(ca, cb) == 0;
#endif
}

static bool is_absolute(const char *p)
{
#if defined(_WIN32)
    return (isalpha((unsigned char)p[0]) && p[1] == ':' && (p[2] == '\\' || p[2] == '/')) ||
           (p[0] == '\\' && p[1] == '\\');
#else
    return p[0] == '/';
#endif
}

static bool is_root(const char *p)
{
    char c[SHIMMY_PATHS_MAX];
    snprintf(c, sizeof c, "%s", p);
    shimmy_fs_strip_seps(c);
#if defined(_WIN32)
    return strlen(c) <= 3 && c[1] == ':';
#else
    return strcmp(c, "/") == 0;
#endif
}

static void parent_dir(const char *path, char *out, size_t cap)
{
    snprintf(out, cap, "%s", path);
    shimmy_fs_strip_seps(out);
    char *slash = strrchr(out, '/');
#if defined(_WIN32)
    char *bslash = strrchr(out, '\\');
    if (!slash || (bslash && bslash > slash))
        slash = bslash;
#endif
    if (slash && slash != out)
        *slash = '\0';
    else
        out[0] = '\0';
}

#if !defined(_WIN32)
static bool data_base_of(const ShimmyPathEnv *env, char *out, size_t cap)
{
    if (has_text(env->xdg_data_home) && env->xdg_data_home[0] == '/') {
        snprintf(out, cap, "%s", env->xdg_data_home);
        shimmy_fs_strip_seps(out);
        return true;
    }
    return has_text(env->home) && shimmy_fs_join(out, cap, env->home, ".local/share");
}
#else
static bool known_folder(int csidl, char *out, size_t cap)
{
    wchar_t w[MAX_PATH];
    if (FAILED(SHGetFolderPathW(NULL, csidl, NULL, 0, w)))
        return false;
    return WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)cap, NULL, NULL) > 0;
}
#endif

static bool refuse_install_dir(const ShimmyGameDescriptor *desc, const ShimmyPaths *paths, const ShimmyUninstallEnv *env,
                               char *err, size_t err_cap)
{
    const char *dir = paths->install_dir;
    if (!has_text(dir) || !is_absolute(dir)) {
        set_err(err, err_cap, "uninstall: the install folder must be an absolute path");
        return true;
    }
    if (is_root(dir)) {
        set_err(err, err_cap, "uninstall: refusing to remove a drive or file system root");
        return true;
    }
#if defined(_WIN32)
    if (same_path(dir, env->path_env.local_app_data)) {
        set_err(err, err_cap, "uninstall: refusing to remove the LOCALAPPDATA folder");
        return true;
    }
#else
    char data_base[SHIMMY_PATHS_MAX];
    if (same_path(dir, env->path_env.home) ||
        (data_base_of(&env->path_env, data_base, sizeof data_base) && same_path(dir, data_base))) {
        set_err(err, err_cap, "uninstall: refusing to remove the home or data base folder");
        return true;
    }
#endif
    char probe[SHIMMY_PATHS_MAX];
    bool marked = (shimmy_fs_join(probe, sizeof probe, dir, "version.txt") && shimmy_fs_exists(probe)) ||
                  (shimmy_fs_join(probe, sizeof probe, dir, SHIMMY_PORTABLE_MARKER) && shimmy_fs_exists(probe)) ||
                  (shimmy_desktop_clean_binary_path(desc, dir, probe, sizeof probe) && shimmy_fs_exists(probe));
    if (!marked) {
        snprintf(err, err_cap,
                 "uninstall: %s holds no version.txt, portable.txt or game binary, so it is not a game install", dir);
        return true;
    }
    return false;
}

static void plan_shortcuts(const ShimmyGameDescriptor *desc, const ShimmyUninstallEnv *env, ShimmyUninstallPlan *p)
{
    char path[SHIMMY_PATHS_MAX];
#if defined(_WIN32)
    char desktop[SHIMMY_PATHS_MAX];
    char programs[SHIMMY_PATHS_MAX];
    char lnk[300];
    snprintf(lnk, sizeof lnk, "%s.lnk", has_text(desc->title) ? desc->title : desc->id);
    if (has_text(env->windows_desktop_dir))
        snprintf(desktop, sizeof desktop, "%s", env->windows_desktop_dir);
    else if (!known_folder(CSIDL_DESKTOPDIRECTORY, desktop, sizeof desktop))
        desktop[0] = '\0';
    if (has_text(env->windows_programs_dir))
        snprintf(programs, sizeof programs, "%s", env->windows_programs_dir);
    else if (!known_folder(CSIDL_PROGRAMS, programs, sizeof programs))
        programs[0] = '\0';
    if (desktop[0] && shimmy_fs_join(path, sizeof path, desktop, lnk) && shimmy_fs_exists(path))
        add_item(p, SHIMMY_UNINSTALL_REMOVE_FILE, SHIMMY_UNINSTALL_ITEM_SHORTCUT, path);
    if (programs[0] && shimmy_fs_join(path, sizeof path, programs, lnk) && shimmy_fs_exists(path))
        add_item(p, SHIMMY_UNINSTALL_REMOVE_FILE, SHIMMY_UNINSTALL_ITEM_SHORTCUT, path);
#else
    char data_base[SHIMMY_PATHS_MAX];
    char leaf[300];
    snprintf(leaf, sizeof leaf, "applications/%s.desktop", desc->id);
    if (data_base_of(&env->path_env, data_base, sizeof data_base)) {
        if (shimmy_fs_join(path, sizeof path, data_base, leaf) && shimmy_fs_exists(path))
            add_item(p, SHIMMY_UNINSTALL_REMOVE_FILE, SHIMMY_UNINSTALL_ITEM_SHORTCUT, path);
        snprintf(leaf, sizeof leaf, "icons/hicolor/256x256/apps/%s.png", desc->id);
        if (shimmy_fs_join(path, sizeof path, data_base, leaf) && shimmy_fs_exists(path))
            add_item(p, SHIMMY_UNINSTALL_REMOVE_FILE, SHIMMY_UNINSTALL_ITEM_ICON, path);
    }
    snprintf(leaf, sizeof leaf, "Desktop/%s.desktop", desc->id);
    if (has_text(env->path_env.home) && shimmy_fs_join(path, sizeof path, env->path_env.home, leaf) &&
        shimmy_fs_exists(path))
        add_item(p, SHIMMY_UNINSTALL_REMOVE_FILE, SHIMMY_UNINSTALL_ITEM_SHORTCUT, path);
#endif
}

bool shimmy_uninstall_plan(const ShimmyGameDescriptor *desc,
                           const ShimmyPaths *paths,
                           ShimmyUninstallChoice choice,
                           const ShimmyUninstallEnv *env,
                           ShimmyUninstallPlan *out,
                           char *err,
                           size_t err_cap)
{
    if (!desc || !has_text(desc->id) || !paths || !env || !out) {
        set_err(err, err_cap, "uninstall: missing descriptor, paths or environment");
        return false;
    }
    memset(out, 0, sizeof *out);
    out->desc = desc;
    out->paths = *paths;
    out->choice = choice;
    if (refuse_install_dir(desc, paths, env, err, err_cap))
        return false;

    bool keep = choice == SHIMMY_UNINSTALL_KEEP_USER_DATA;
    bool portable = paths->mode == SHIMMY_INSTALL_PORTABLE;
    const char *install = paths->install_dir;

    bool crash_inside_install = !portable && has_text(paths->crash_dir) && shimmy_fs_path_within(paths->crash_dir, install);
    if (keep) {
        for (size_t i = 0; i < desc->preserved_user_path_count && desc->preserved_user_paths; ++i)
            add_preserved(out, desc->preserved_user_paths[i]);
        if (portable)
            add_preserved(out, SHIMMY_PORTABLE_USER_DIR);
        else if (crash_inside_install)
            add_preserved(out, SHIMMY_CRASH_DIR_NAME);
    }
    add_item(out, keep && out->preserved_count ? SHIMMY_UNINSTALL_REMOVE_TREE_KEEP : SHIMMY_UNINSTALL_REMOVE_TREE,
             SHIMMY_UNINSTALL_ITEM_INSTALL, install);
    for (size_t i = 0; i < out->preserved_count; ++i) {
        char kept[SHIMMY_PATHS_MAX];
        if (shimmy_fs_join(kept, sizeof kept, install, out->preserved[i]) && shimmy_fs_exists(kept)) {
            ShimmyUninstallItemKind k =
                (crash_inside_install && strcmp(out->preserved[i], SHIMMY_CRASH_DIR_NAME) == 0)
                    ? SHIMMY_UNINSTALL_ITEM_CRASH_REPORTS
                    : SHIMMY_UNINSTALL_ITEM_PRESERVED;
            add_item(out, SHIMMY_UNINSTALL_KEEP, k, kept);
        }
    }
    if (portable)
        return true; /* Portable never wrote outside its own folder. */

    bool user_inside = shimmy_fs_path_within(paths->user_dir, install);
    if (has_text(paths->user_dir) && !user_inside && shimmy_fs_exists(paths->user_dir))
        add_item(out, keep ? SHIMMY_UNINSTALL_KEEP : SHIMMY_UNINSTALL_REMOVE_TREE, SHIMMY_UNINSTALL_ITEM_USER_DATA,
                 paths->user_dir);
    bool crash_covered = shimmy_fs_path_within(paths->crash_dir, install) ||
                         (!user_inside && shimmy_fs_path_within(paths->crash_dir, paths->user_dir));
    if (has_text(paths->crash_dir) && !crash_covered && shimmy_fs_exists(paths->crash_dir)) {
        add_item(out, keep ? SHIMMY_UNINSTALL_KEEP : SHIMMY_UNINSTALL_REMOVE_TREE,
                 SHIMMY_UNINSTALL_ITEM_CRASH_REPORTS, paths->crash_dir);
        if (!keep) {
            char parent[SHIMMY_PATHS_MAX];
            parent_dir(paths->crash_dir, parent, sizeof parent);
            if (parent[0])
                add_item(out, SHIMMY_UNINSTALL_REMOVE_IF_EMPTY, SHIMMY_UNINSTALL_ITEM_CRASH_REPORTS, parent);
        }
    }
    plan_shortcuts(desc, env, out);
    return true;
}

static const char *kind_label(ShimmyUninstallItemKind kind)
{
    switch (kind) {
    case SHIMMY_UNINSTALL_ITEM_INSTALL:
        return "game files";
    case SHIMMY_UNINSTALL_ITEM_USER_DATA:
        return "user data";
    case SHIMMY_UNINSTALL_ITEM_CRASH_REPORTS:
        return "crash reports";
    case SHIMMY_UNINSTALL_ITEM_SHORTCUT:
        return "shortcut";
    case SHIMMY_UNINSTALL_ITEM_ICON:
        return "menu icon";
    case SHIMMY_UNINSTALL_ITEM_PRESERVED:
        return "user data";
    }
    return "";
}

size_t shimmy_uninstall_format_plan(const ShimmyUninstallPlan *plan, char *out, size_t out_cap)
{
    if (!plan || !out || out_cap == 0)
        return 0;
    size_t used = 0;
    out[0] = '\0';
    for (size_t i = 0; i < plan->item_count; ++i) {
        const ShimmyUninstallItem *it = &plan->items[i];
        const char *verb = "Remove";
        if (it->action == SHIMMY_UNINSTALL_KEEP)
            verb = "Keep";
        else if (it->action == SHIMMY_UNINSTALL_REMOVE_IF_EMPTY)
            verb = "Tidy";
        int n = snprintf(out + used, out_cap - used, "%-7s %-14s %s\n", verb, kind_label(it->kind), it->path);
        if (n < 0 || (size_t)n >= out_cap - used)
            break;
        used += (size_t)n;
    }
    return used;
}

/* ---- execute ---- */

typedef struct {
    const ShimmyUninstallPlan *plan;
    const char *dir;
    const char *rel;
    ShimmyUninstallResult *result;
} KeepWalk;

static void note_failure(ShimmyUninstallResult *r, const char *what, const char *path)
{
    r->failed++;
    if (!r->first_error[0])
        snprintf(r->first_error, sizeof r->first_error, "%.120s: %.380s", what, path);
}

static bool rel_is_preserved(const ShimmyUninstallPlan *p, const char *rel)
{
    for (size_t i = 0; i < p->preserved_count; ++i) {
        size_t n = strlen(p->preserved[i]);
        if (strncmp(rel, p->preserved[i], n) == 0 && (rel[n] == '\0' || rel[n] == '/'))
            return true;
    }
    return false;
}

static bool rel_holds_preserved(const ShimmyUninstallPlan *p, const char *rel)
{
    size_t n = strlen(rel);
    for (size_t i = 0; i < p->preserved_count; ++i)
        if (strncmp(p->preserved[i], rel, n) == 0 && p->preserved[i][n] == '/')
            return true;
    return false;
}

static void remove_except(const ShimmyUninstallPlan *p, const char *dir, const char *rel, ShimmyUninstallResult *r);

static bool keep_walk_entry(const char *name, bool is_dir, void *userdata)
{
    KeepWalk *k = (KeepWalk *)userdata;
    char child_rel[SHIMMY_PATHS_MAX];
    char child[SHIMMY_PATHS_MAX];
    snprintf(child_rel, sizeof child_rel, "%s%s%s", k->rel, k->rel[0] ? "/" : "", name);
    if (!shimmy_fs_join(child, sizeof child, k->dir, name)) {
        note_failure(k->result, "path too long", name);
        return true;
    }
    if (rel_is_preserved(k->plan, child_rel)) {
        k->result->kept++;
        return true;
    }
    if (is_dir && rel_holds_preserved(k->plan, child_rel)) {
        remove_except(k->plan, child, child_rel, k->result);
        return true;
    }
    char err[512];
    if (shimmy_fs_remove_tree(child, err, sizeof err))
        k->result->removed++;
    else
        note_failure(k->result, "cannot remove", child);
    return true;
}

static void remove_except(const ShimmyUninstallPlan *p, const char *dir, const char *rel, ShimmyUninstallResult *r)
{
    KeepWalk k = {p, dir, rel, r};
    if (!shimmy_fs_list(dir, keep_walk_entry, &k)) {
        note_failure(r, "cannot list", dir);
        return;
    }
    /* A folder left empty goes too. A folder still holding kept data stays. */
    shimmy_fs_remove_empty_dir(dir);
}

typedef struct {
    bool any;
} EmptyProbe;

static bool probe_entry(const char *name, bool is_dir, void *userdata)
{
    (void)name;
    (void)is_dir;
    ((EmptyProbe *)userdata)->any = true;
    return false;
}

bool shimmy_uninstall_execute(const ShimmyUninstallPlan *plan, ShimmyUninstallResult *result)
{
    if (!plan || !result)
        return false;
    memset(result, 0, sizeof *result);
    char err[512];
    for (size_t i = 0; i < plan->item_count; ++i) {
        const ShimmyUninstallItem *it = &plan->items[i];
        switch (it->action) {
        case SHIMMY_UNINSTALL_REMOVE_TREE:
            if (shimmy_fs_remove_tree(it->path, err, sizeof err))
                result->removed++;
            else
                note_failure(result, err, it->path);
            break;
        case SHIMMY_UNINSTALL_REMOVE_TREE_KEEP:
            if (shimmy_fs_is_dir(it->path))
                remove_except(plan, it->path, "", result);
            break;
        case SHIMMY_UNINSTALL_REMOVE_FILE:
            if (shimmy_fs_remove_file(it->path))
                result->removed++;
            else
                note_failure(result, "cannot remove file", it->path);
            break;
        case SHIMMY_UNINSTALL_REMOVE_IF_EMPTY: {
            EmptyProbe probe = {false};
            if (shimmy_fs_is_dir(it->path) && shimmy_fs_list(it->path, probe_entry, &probe) && !probe.any)
                shimmy_fs_remove_empty_dir(it->path);
            break;
        }
        case SHIMMY_UNINSTALL_KEEP:
            break;
        }
    }
    return result->failed == 0;
}

/* ---- command line ---- */

bool shimmy_uninstall_parse_args(int argc, char **argv, ShimmyUninstallArgs *args, char *err, size_t err_cap)
{
    if (!args)
        return false;
    memset(args, 0, sizeof *args);
    bool keep = false;
    bool remove_all = false;
    for (int i = 1; i < argc && argv; ++i) {
        const char *a = argv[i];
        if (!a)
            continue;
        if (strcmp(a, "--uninstall") == 0) {
            args->uninstall = true;
        } else if (strcmp(a, "--silent") == 0) {
            args->silent = true;
        } else if (strcmp(a, "--keep-user-data") == 0) {
            keep = true;
        } else if (strcmp(a, "--remove-everything") == 0) {
            remove_all = true;
        } else if (strcmp(a, "--install-dir") == 0) {
            if (i + 1 >= argc || !argv[i + 1] || !argv[i + 1][0]) {
                set_err(err, err_cap, "uninstall: --install-dir needs a folder");
                return false;
            }
            snprintf(args->install_dir, sizeof args->install_dir, "%s", argv[++i]);
        } else if (strncmp(a, "--install-dir=", 14) == 0 && a[14]) {
            snprintf(args->install_dir, sizeof args->install_dir, "%s", a + 14);
        } else {
            snprintf(err, err_cap, "uninstall: unknown argument %.200s", a);
            return false;
        }
    }
    if (!args->uninstall) {
        memset(args, 0, sizeof *args);
        return true;
    }
    if (keep && remove_all) {
        set_err(err, err_cap, "uninstall: choose --keep-user-data or --remove-everything, not both");
        return false;
    }
    args->choice_given = keep || remove_all;
    args->choice = remove_all ? SHIMMY_UNINSTALL_REMOVE_EVERYTHING : SHIMMY_UNINSTALL_KEEP_USER_DATA;
    if (args->silent && !args->choice_given) {
        set_err(err, err_cap, "uninstall: --silent needs --keep-user-data or --remove-everything");
        return false;
    }
    return true;
}

static bool absolute_path(const char *in, char *out, size_t cap)
{
    if (is_absolute(in)) {
        snprintf(out, cap, "%s", in);
        return strlen(in) < cap;
    }
#if defined(_WIN32)
    wchar_t win[MAX_PATH * 4];
    wchar_t wout[MAX_PATH * 4];
    if (MultiByteToWideChar(CP_UTF8, 0, in, -1, win, MAX_PATH * 4) <= 0 ||
        !GetFullPathNameW(win, MAX_PATH * 4, wout, NULL))
        return false;
    return WideCharToMultiByte(CP_UTF8, 0, wout, -1, out, (int)cap, NULL, NULL) > 0;
#else
    char cwd[SHIMMY_PATHS_MAX];
    if (!getcwd(cwd, sizeof cwd))
        return false;
    return shimmy_fs_join(out, cap, cwd, in);
#endif
}

static bool has_flag(int argc, char **argv, const char *flag)
{
    for (int i = 1; i < argc && argv; ++i)
        if (argv[i] && strcmp(argv[i], flag) == 0)
            return true;
    return false;
}

#if defined(_WIN32)
/* Windows cannot delete a running executable. When the uninstaller runs from inside the install
 * folder it starts a copy of itself from the temp folder with the same choices and exits. The copy
 * is a few hundred kilobytes and the OS temp cleanup removes it. */
static int relaunch_from_temp(const ShimmyGameDescriptor *desc, const ShimmyUninstallArgs *args, const char *install_dir)
{
    wchar_t self[MAX_PATH * 4];
    wchar_t temp_dir[MAX_PATH];
    wchar_t copy[MAX_PATH * 2];
    wchar_t wid[128];
    wchar_t wdir[MAX_PATH * 4];
    if (!GetModuleFileNameW(NULL, self, MAX_PATH * 4) || !GetTempPathW(MAX_PATH, temp_dir) ||
        MultiByteToWideChar(CP_UTF8, 0, desc->id, -1, wid, 128) <= 0 ||
        MultiByteToWideChar(CP_UTF8, 0, install_dir, -1, wdir, MAX_PATH * 4) <= 0)
        return 1;
    _snwprintf(copy, MAX_PATH * 2, L"%ls%ls-uninstall-%lu.exe", temp_dir, wid, (unsigned long)GetCurrentProcessId());
    copy[MAX_PATH * 2 - 1] = L'\0';
    if (!CopyFileW(self, copy, FALSE))
        return 1;
    wchar_t cmd[MAX_PATH * 8];
    _snwprintf(cmd, MAX_PATH * 8, L"\"%ls\" --uninstall --install-dir \"%ls\"%ls%ls", copy, wdir,
               args->silent ? L" --silent" : L"",
               !args->choice_given ? L""
               : args->choice == SHIMMY_UNINSTALL_REMOVE_EVERYTHING ? L" --remove-everything"
                                                                     : L" --keep-user-data");
    cmd[MAX_PATH * 8 - 1] = L'\0';
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof si);
    memset(&pi, 0, sizeof pi);
    si.cb = sizeof si;
    if (!CreateProcessW(copy, cmd, NULL, NULL, FALSE, 0, NULL, temp_dir, &si, &pi))
        return 1;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 0;
}
#endif

int shimmy_uninstall_main(const ShimmyGameDescriptor *desc, int argc, char **argv)
{
    if (!has_flag(argc, argv, "--uninstall"))
        return -1;
    ShimmyUninstallArgs args;
    char err[768];
    err[0] = '\0';
    if (!desc || !shimmy_uninstall_parse_args(argc, argv, &args, err, sizeof err)) {
        fprintf(stderr, "%s\n", err[0] ? err : "uninstall: missing descriptor");
        return 2;
    }
    char install_dir[SHIMMY_PATHS_MAX];
    if (args.install_dir[0]) {
        /* A relative folder on the command line means relative to the current folder. */
        if (!absolute_path(args.install_dir, install_dir, sizeof install_dir)) {
            fprintf(stderr, "uninstall: cannot resolve %s\n", args.install_dir);
            return 1;
        }
    } else if (!shimmy_paths_binary_dir(install_dir, sizeof install_dir)) {
        fprintf(stderr, "uninstall: cannot read the running executable folder\n");
        return 1;
    }
#if defined(_WIN32)
    char self[SHIMMY_PATHS_MAX];
    if (shimmy_paths_binary_path(self, sizeof self) && shimmy_fs_path_within(self, install_dir)) {
        if (relaunch_from_temp(desc, &args, install_dir) == 0)
            return 0;
        fprintf(stderr, "uninstall: cannot start the uninstaller from the temp folder\n");
        return 1;
    }
#endif
    ShimmyPathEnv env;
    shimmy_paths_env_current(&env);
    ShimmyPaths paths;
    if (!shimmy_paths_resolve_with(desc, install_dir, &env, &paths, err, sizeof err)) {
        fprintf(stderr, "%s\n", err);
        return 1;
    }
    if (!args.silent)
        return shimmy_uninstall_run_gui_choice(desc, &paths, args.choice);

    ShimmyUninstallEnv uenv;
    memset(&uenv, 0, sizeof uenv);
    uenv.path_env = env;
    ShimmyUninstallPlan *plan = (ShimmyUninstallPlan *)malloc(sizeof *plan);
    if (!plan)
        return 1;
    int rc = 1;
    if (!shimmy_uninstall_plan(desc, &paths, args.choice, &uenv, plan, err, sizeof err)) {
        fprintf(stderr, "%s\n", err);
    } else {
        ShimmyUninstallResult result;
        bool ok = shimmy_uninstall_execute(plan, &result);
        printf("%s %s uninstall (%s, %s): removed %zu, kept %zu, failed %zu\n", desc->title ? desc->title : desc->id,
               desc->version ? desc->version : "", shimmy_install_mode_name(paths.mode),
               shimmy_uninstall_choice_name(args.choice), result.removed, result.kept, result.failed);
        if (!ok)
            fprintf(stderr, "uninstall: %s\n", result.first_error);
        rc = ok ? 0 : 1;
    }
    free(plan);
    return rc;
}
