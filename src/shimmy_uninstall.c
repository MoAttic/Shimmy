/* SPDX-License-Identifier: MIT */
/* Uninstaller engine and command line. The dialog lives in shimmy_uninstall_ui.c. */
#include "shimmy/uninstall.h"
#include "shimmy/desktop.h"
#include "shimmy/paths.h"
#include "shimmy_fs.h"
#include "shimmy_uninstall_ui.h"
#include "shimmy_format.h"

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

/** Buffer sizes and limits of this file. */
enum {
    CHILD_CAUSE_BYTES = 512,
    MAIN_CAUSE_BYTES = 768,
    EXIT_BAD_ARGUMENTS = 2
};

#if defined(_WIN32)
/** Sizes of the Windows uninstaller: shortcut names and the wide buffers of the relaunch. */
enum {
    DRIVE_ROOT_BYTES = 3,
    SHORTCUT_STEM_BYTES = 250,
    SHORTCUT_NAME_BYTES = 256,
    WIDE_ID_CHARS = 128,
    LONG_PATH_CHARS = MAX_PATH * 4,
    COPY_PATH_CHARS = MAX_PATH * 2,
    COMMAND_CHARS = MAX_PATH * 8
};
#else
/** The longest shortcut or icon path below its base folder. */
enum { SHORTCUT_LEAF_BYTES = 300 };
#endif

static const char k_install_dir_flag[] = "--install-dir=";
static const char k_line[] = "%s\n";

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

const char *shimmy_uninstall_choice_name(ShimmyUninstallChoice choice)
{
    return choice == SHIMMY_UNINSTALL_REMOVE_EVERYTHING ? "Remove Everything" : "Keep User Data";
}

/* ---- plan ---- */

/** Appends one path to the plan. False when it is empty, too long or there are too many. */
static bool add_item(ShimmyUninstallPlan *p, ShimmyUninstallAction action, ShimmyUninstallItemKind kind,
                     const char *path)
{
    if (p->item_count >= SHIMMY_UNINSTALL_MAX_ITEMS || !has_text(path)) {
        return false;
    }
    ShimmyUninstallItem *it = &p->items[p->item_count];
    int n = snprintf(it->path, sizeof it->path, "%s", path);
    if (n < 0 || (size_t)n >= sizeof it->path) {
        return false;
    }
    it->action = action;
    it->kind = kind;
    p->item_count++;
    return true;
}

/** True when a path segment is "..". */
static bool climbs(const char *rel)
{
    for (const char *p = rel; *p;) {
        size_t n = strcspn(p, "/");
        if (n == 2 && p[0] == '.' && p[1] == '.') {
            return true;
        }
        p += n;
        while (*p == '/') {
            ++p;
        }
    }
    return false;
}

/** Adds one path that must survive. False when it cannot be honored, since dropping it would delete
 * what the player asked to keep. */
static bool add_preserved(ShimmyUninstallPlan *p, const char *rel)
{
    if (!has_text(rel)) {
        return true;
    }
    if (p->preserved_count >= SHIMMY_UNINSTALL_MAX_PRESERVED) {
        return false;
    }
    char *dst = p->preserved[p->preserved_count];
    size_t n = 0;
    while (*rel == '/' || *rel == '\\') {
        ++rel;
    }
    for (; *rel; ++rel) {
        if (n + 1 >= sizeof p->preserved[0]) {
            return false;
        }
        dst[n++] = (*rel == '\\') ? '/' : *rel;
    }
    while (n > 0 && dst[n - 1] == '/') {
        --n;
    }
    dst[n] = '\0';
    if (n == 0 || strcmp(dst, ".") == 0 || climbs(dst)) {
        return false;
    }
    p->preserved_count++;
    return true;
}

/** Tells whether two paths name one folder. */
static bool same_path(const char *a, const char *b)
{
    if (!has_text(a) || !has_text(b)) {
        return false;
    }
    char ca[SHIMMY_PATHS_MAX];
    char cb[SHIMMY_PATHS_MAX];
    /* A path too long to compare counts as the same folder, so the uninstall refuses it. */
    if (!shimmy_format(ca, sizeof ca, "%s", a) || !shimmy_format(cb, sizeof cb, "%s", b)) {
        return true;
    }
    shimmy_fs_strip_seps(ca);
    shimmy_fs_strip_seps(cb);
#if defined(_WIN32)
    return _stricmp(ca, cb) == 0;
#else
    return strcmp(ca, cb) == 0;
#endif
}

/** Tells whether a path starts at a root. */
static bool is_absolute(const char *p)
{
#if defined(_WIN32)
    bool drive = isalpha((unsigned char)p[0]) && p[1] == ':';
    bool separated = p[2] == '\\' || p[2] == '/';
    bool rooted = drive && separated;
    bool share = p[0] == '\\' && p[1] == '\\';
    return rooted || share;
#else
    return p[0] == '/';
#endif
}

/** Tells whether a path is a drive or file system root. */
static bool is_root(const char *p)
{
    char c[SHIMMY_PATHS_MAX];
    if (!shimmy_format(c, sizeof c, "%s", p)) {
        return true;
    }
    shimmy_fs_strip_seps(c);
#if defined(_WIN32)
    return strlen(c) <= DRIVE_ROOT_BYTES && c[1] == ':';
#else
    return strcmp(c, "/") == 0;
#endif
}

/** Writes the folder above path, or nothing when there is none below a root. */
static void parent_dir(const char *path, char *out, size_t cap)
{
    if (!shimmy_format(out, cap, "%s", path)) {
        return;
    }
    shimmy_fs_strip_seps(out);
    char *slash = strrchr(out, '/');
#if defined(_WIN32)
    char *bslash = strrchr(out, '\\');
    bool later = bslash && slash && bslash > slash;
    if (!slash || later) {
        slash = bslash;
    }
#endif
    if (slash && slash != out) {
        *slash = '\0';
    } else {
        out[0] = '\0';
    }
}

#if !defined(_WIN32)
/** Writes the data folder of the player: XDG_DATA_HOME, else .local/share in the home folder. */
static bool data_base_of(const ShimmyPathEnv *env, char *out, size_t cap)
{
    if (has_text(env->xdg_data_home) && env->xdg_data_home[0] == '/') {
        if (!shimmy_format(out, cap, "%s", env->xdg_data_home)) {
            return false;
        }
        shimmy_fs_strip_seps(out);
        return true;
    }
    return has_text(env->home) && shimmy_fs_join(out, cap, env->home, ".local/share");
}
#else
/** Writes a Windows shell folder. */
static bool known_folder(int csidl, char *out, size_t cap)
{
    wchar_t w[MAX_PATH];
    if (FAILED(SHGetFolderPathW(NULL, csidl, NULL, 0, w))) {
        return false;
    }
    return WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)cap, NULL, NULL) > 0;
}
#endif

/** Refuses a folder that belongs to the player or the system as a whole. */
static bool refuse_shared_dir(const char *dir, const ShimmyUninstallEnv *env, char *err, size_t err_cap)
{
#if defined(_WIN32)
    if (same_path(dir, env->path_env.local_app_data)) {
        set_err(err, err_cap, "uninstall: refusing to remove the LOCALAPPDATA folder");
        return true;
    }
#else
    char data_base[SHIMMY_PATHS_MAX];
    bool shared = same_path(dir, env->path_env.home);
    if (!shared && data_base_of(&env->path_env, data_base, sizeof data_base)) {
        shared = same_path(dir, data_base);
    }
    if (shared) {
        set_err(err, err_cap, "uninstall: refusing to remove the home or data base folder");
        return true;
    }
#endif
    return false;
}

/** Tells whether dir holds leaf. */
static bool holds(const char *dir, const char *leaf)
{
    char probe[SHIMMY_PATHS_MAX];
    return shimmy_fs_join(probe, sizeof probe, dir, leaf) && shimmy_fs_exists(probe);
}

/** Refuses an install folder that is not safe to remove, with the cause in err. */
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
    if (refuse_shared_dir(dir, env, err, err_cap)) {
        return true;
    }
    char probe[SHIMMY_PATHS_MAX];
    bool marked = holds(dir, "version.txt") || holds(dir, SHIMMY_PORTABLE_MARKER);
    if (!marked) {
        marked = shimmy_desktop_clean_binary_path(desc, dir, probe, sizeof probe) && shimmy_fs_exists(probe);
    }
    if (!marked) {
        shimmy_format_clip(err, err_cap,
                           "uninstall: %s holds no version.txt, portable.txt or game binary, so it is not a game install", dir);
        return true;
    }
    return false;
}

/** Adds base/leaf when it exists. */
static bool add_if_present(ShimmyUninstallPlan *p, ShimmyUninstallItemKind kind, const char *base, const char *leaf)
{
    char path[SHIMMY_PATHS_MAX];
    if (!shimmy_fs_join(path, sizeof path, base, leaf)) {
        return false;
    }
    return !shimmy_fs_exists(path) || add_item(p, SHIMMY_UNINSTALL_REMOVE_FILE, kind, path);
}

#if defined(_WIN32)
/** Writes a shortcut folder: the one the caller named, else the shell folder, else nothing. */
static bool shortcut_folder(const char *given, int csidl, char *out, size_t cap)
{
    if (has_text(given)) {
        return shimmy_format(out, cap, "%s", given);
    }
    if (!known_folder(csidl, out, cap)) {
        out[0] = '\0';
    }
    return true;
}

/** Plans the removal of the Desktop and Start Menu shortcuts. */
static bool plan_shortcuts(const ShimmyGameDescriptor *desc, const ShimmyUninstallEnv *env, ShimmyUninstallPlan *p)
{
    char desktop[SHIMMY_PATHS_MAX];
    char programs[SHIMMY_PATHS_MAX];
    char stem[SHORTCUT_STEM_BYTES];
    char lnk[SHORTCUT_NAME_BYTES];
    if (!shimmy_desktop_shortcut_stem(has_text(desc->title) ? desc->title : desc->id, stem, sizeof stem)) {
        return false;
    }
    if (!shimmy_format(lnk, sizeof lnk, "%s.lnk", stem)) {
        return false;
    }
    if (!shortcut_folder(env->windows_desktop_dir, CSIDL_DESKTOPDIRECTORY, desktop, sizeof desktop) ||
        !shortcut_folder(env->windows_programs_dir, CSIDL_PROGRAMS, programs, sizeof programs)) {
        return false;
    }
    if (desktop[0] && !add_if_present(p, SHIMMY_UNINSTALL_ITEM_SHORTCUT, desktop, lnk)) {
        return false;
    }
    return !programs[0] || add_if_present(p, SHIMMY_UNINSTALL_ITEM_SHORTCUT, programs, lnk);
}
#else
/** Plans the removal of the menu entry and icon below the data folder. */
static bool plan_menu_files(const ShimmyGameDescriptor *desc, const char *data_base, ShimmyUninstallPlan *p)
{
    char leaf[SHORTCUT_LEAF_BYTES];
    if (!shimmy_format(leaf, sizeof leaf, "applications/%s.desktop", desc->id) ||
        !add_if_present(p, SHIMMY_UNINSTALL_ITEM_SHORTCUT, data_base, leaf)) {
        return false;
    }
    return shimmy_format(leaf, sizeof leaf, "icons/hicolor/256x256/apps/%s.png", desc->id) &&
           add_if_present(p, SHIMMY_UNINSTALL_ITEM_ICON, data_base, leaf);
}

/** Plans the removal of the menu entry, the icon and the Desktop shortcut. */
static bool plan_shortcuts(const ShimmyGameDescriptor *desc, const ShimmyUninstallEnv *env, ShimmyUninstallPlan *p)
{
    char data_base[SHIMMY_PATHS_MAX];
    char leaf[SHORTCUT_LEAF_BYTES];
    /* A menu entry name too long refuses the plan even without a data folder. */
    if (!shimmy_format(leaf, sizeof leaf, "applications/%s.desktop", desc->id)) {
        return false;
    }
    if (data_base_of(&env->path_env, data_base, sizeof data_base) && !plan_menu_files(desc, data_base, p)) {
        return false;
    }
    if (!shimmy_format(leaf, sizeof leaf, "Desktop/%s.desktop", desc->id)) {
        return false;
    }
    return !has_text(env->path_env.home) ||
           add_if_present(p, SHIMMY_UNINSTALL_ITEM_SHORTCUT, env->path_env.home, leaf);
}
#endif

/** Sets the cause of a plan that could not list everything. */
static bool refuse_long_plan(char *err, size_t err_cap)
{
    set_err(err, err_cap, "uninstall: a path is too long or there are too many, so nothing is removed");
    return false;
}

/** What the plan builder decided about one uninstall. */
typedef struct {
    bool keep;
    bool portable;
    bool crash_inside_install;
} PlanFacts;

/** Records every path below the install folder that must survive. */
static bool collect_preserved(const ShimmyGameDescriptor *desc, const PlanFacts *facts, ShimmyUninstallPlan *out)
{
    bool kept_all = true;
    for (size_t i = 0; i < desc->preserved_user_path_count && desc->preserved_user_paths; ++i) {
        kept_all = kept_all && add_preserved(out, desc->preserved_user_paths[i]);
    }
    if (facts->portable) {
        kept_all = kept_all && add_preserved(out, SHIMMY_PORTABLE_USER_DIR);
    } else if (facts->crash_inside_install) {
        kept_all = kept_all && add_preserved(out, SHIMMY_CRASH_DIR_NAME);
    }
    return kept_all;
}

/** The action on a folder that goes: a walk when the game may hold player images in it. */
static ShimmyUninstallAction removal_of(const ShimmyGameDescriptor *desc)
{
    return desc->is_player_image ? SHIMMY_UNINSTALL_REMOVE_TREE_KEEP : SHIMMY_UNINSTALL_REMOVE_TREE;
}

/** Lists the install folder and the paths kept inside it. */
static bool plan_install(const PlanFacts *facts, ShimmyUninstallPlan *out)
{
    const char *install = out->paths.install_dir;
    /* Paths are collected only for Keep User Data, so a count above zero means that choice. */
    ShimmyUninstallAction action = out->preserved_count ? SHIMMY_UNINSTALL_REMOVE_TREE_KEEP : removal_of(out->desc);
    bool listed = add_item(out, action, SHIMMY_UNINSTALL_ITEM_INSTALL, install);
    for (size_t i = 0; i < out->preserved_count; ++i) {
        char kept[SHIMMY_PATHS_MAX];
        if (shimmy_fs_join(kept, sizeof kept, install, out->preserved[i]) && shimmy_fs_exists(kept)) {
            bool crash = facts->crash_inside_install && strcmp(out->preserved[i], SHIMMY_CRASH_DIR_NAME) == 0;
            ShimmyUninstallItemKind k =
                crash ? SHIMMY_UNINSTALL_ITEM_CRASH_REPORTS : SHIMMY_UNINSTALL_ITEM_PRESERVED;
            listed &= add_item(out, SHIMMY_UNINSTALL_KEEP, k, kept);
        }
    }
    return listed;
}

/** Lists the per-user data and crash folders that lie outside the install folder. */
static bool plan_user_folders(const PlanFacts *facts, ShimmyUninstallPlan *out)
{
    const ShimmyPaths *paths = &out->paths;
    const char *install = paths->install_dir;
    ShimmyUninstallAction action = facts->keep ? SHIMMY_UNINSTALL_KEEP : removal_of(out->desc);
    bool listed = true;
    bool user_inside = shimmy_fs_path_within(paths->user_dir, install);
    if (has_text(paths->user_dir) && !user_inside && shimmy_fs_exists(paths->user_dir)) {
        listed &= add_item(out, action, SHIMMY_UNINSTALL_ITEM_USER_DATA, paths->user_dir);
    }
    bool crash_covered = shimmy_fs_path_within(paths->crash_dir, install);
    if (!crash_covered && !user_inside) {
        crash_covered = shimmy_fs_path_within(paths->crash_dir, paths->user_dir);
    }
    if (!has_text(paths->crash_dir) || crash_covered || !shimmy_fs_exists(paths->crash_dir)) {
        return listed;
    }
    listed &= add_item(out, action, SHIMMY_UNINSTALL_ITEM_CRASH_REPORTS, paths->crash_dir);
    if (!facts->keep) {
        char parent[SHIMMY_PATHS_MAX];
        parent_dir(paths->crash_dir, parent, sizeof parent);
        if (parent[0]) {
            listed &= add_item(out, SHIMMY_UNINSTALL_REMOVE_IF_EMPTY, SHIMMY_UNINSTALL_ITEM_CRASH_REPORTS, parent);
        }
    }
    return listed;
}

bool shimmy_uninstall_plan(const ShimmyGameDescriptor *desc,
                           const ShimmyPaths *paths,
                           ShimmyUninstallChoice choice,
                           const ShimmyUninstallEnv *env,
                           ShimmyUninstallPlan *out,
                           char *err,
                           size_t err_cap)
{
    bool named = desc && has_text(desc->id);
    bool given = paths && env && out;
    if (!named || !given) {
        set_err(err, err_cap, "uninstall: missing descriptor, paths or environment");
        return false;
    }
    memset(out, 0, sizeof *out);
    out->desc = desc;
    out->paths = *paths;
    out->choice = choice;
    if (refuse_install_dir(desc, paths, env, err, err_cap)) {
        return false;
    }

    PlanFacts facts;
    facts.keep = choice == SHIMMY_UNINSTALL_KEEP_USER_DATA;
    facts.portable = paths->mode == SHIMMY_INSTALL_PORTABLE;
    facts.crash_inside_install = !facts.portable && has_text(paths->crash_dir) &&
                                 shimmy_fs_path_within(paths->crash_dir, paths->install_dir);
    if (facts.keep && !collect_preserved(desc, &facts, out)) {
        set_err(err, err_cap, "uninstall: a user data path of this game cannot be kept, so nothing is removed");
        return false;
    }
    bool listed = plan_install(&facts, out);
    if (facts.portable) { /* Portable never wrote outside its own folder. */
        return listed || refuse_long_plan(err, err_cap);
    }
    listed &= plan_user_folders(&facts, out);
    listed = plan_shortcuts(desc, env, out) && listed;
    return listed || refuse_long_plan(err, err_cap);
}

/** Names what a path holds, for the listing. */
static const char *kind_label(ShimmyUninstallItemKind kind)
{
    static const char k_user_data[] = "user data";
    switch (kind) {
    case SHIMMY_UNINSTALL_ITEM_INSTALL:
        return "game files";
    case SHIMMY_UNINSTALL_ITEM_USER_DATA:
        return k_user_data;
    case SHIMMY_UNINSTALL_ITEM_CRASH_REPORTS:
        return "crash reports";
    case SHIMMY_UNINSTALL_ITEM_SHORTCUT:
        return "shortcut";
    case SHIMMY_UNINSTALL_ITEM_ICON:
        return "menu icon";
    case SHIMMY_UNINSTALL_ITEM_PRESERVED:
        return k_user_data;
    }
    return "";
}

size_t shimmy_uninstall_format_plan(const ShimmyUninstallPlan *plan, char *out, size_t out_cap)
{
    if (!plan || !out || out_cap == 0) {
        return 0;
    }
    size_t used = 0;
    out[0] = '\0';
    for (size_t i = 0; i < plan->item_count; ++i) {
        const ShimmyUninstallItem *it = &plan->items[i];
        const char *verb = "Remove";
        if (it->action == SHIMMY_UNINSTALL_KEEP) {
            verb = "Keep";
        } else if (it->action == SHIMMY_UNINSTALL_REMOVE_IF_EMPTY) {
            verb = "Tidy";
        }
        bool images_stay = it->action == SHIMMY_UNINSTALL_REMOVE_TREE_KEEP && plan->desc->is_player_image;
        int n = snprintf(out + used, out_cap - used, "%-7s %-14s %s%s\n", verb, kind_label(it->kind), it->path,
                         images_stay ? " (your disc images stay)" : "");
        if (n < 0 || (size_t)n >= out_cap - used) {
            break;
        }
        used += (size_t)n;
    }
    return used;
}

/* ---- execute ---- */

/** Where a walk that keeps some paths is. */
typedef struct {
    const ShimmyUninstallPlan *plan;
    const char *dir;
    const char *rel;
    ShimmyUninstallResult *result;
} KeepWalk;

/** Counts a failure and remembers the first one. */
static void note_failure(ShimmyUninstallResult *r, const char *what, const char *path)
{
    r->failed++;
    if (!r->first_error[0]) {
        shimmy_format_clip(r->first_error, sizeof r->first_error, "%.120s: %.380s", what, path);
    }
}

/** Lists the kept paths of a plan the way the shared preserved path rule reads them. */
static size_t kept_paths(const ShimmyUninstallPlan *p, const char *out[SHIMMY_UNINSTALL_MAX_PRESERVED])
{
    for (size_t i = 0; i < p->preserved_count; ++i) {
        out[i] = p->preserved[i];
    }
    return p->preserved_count;
}

static void remove_except(const ShimmyUninstallPlan *p, const char *dir, const char *rel, ShimmyUninstallResult *r);

/** Removes one name of a walked folder unless it is kept or holds something kept. */
static bool keep_walk_entry(const char *name, bool is_dir, void *userdata)
{
    KeepWalk *k = (KeepWalk *)userdata;
    char child_rel[SHIMMY_PATHS_MAX];
    char child[SHIMMY_PATHS_MAX];
    int n = snprintf(child_rel, sizeof child_rel, "%s%s%s", k->rel, k->rel[0] ? "/" : "", name);
    bool fits = n >= 0 && (size_t)n < sizeof child_rel;
    if (!fits || !shimmy_fs_join(child, sizeof child, k->dir, name)) {
        note_failure(k->result, "path too long", name);
        return true;
    }
    const char *kept[SHIMMY_UNINSTALL_MAX_PRESERVED];
    size_t kept_count = kept_paths(k->plan, kept);
    const ShimmyGameDescriptor *desc = k->plan->desc;
    bool image = !is_dir && desc->is_player_image && desc->is_player_image(child_rel, desc->userdata);
    if (image || shimmy_path_is_preserved(child_rel, kept, kept_count)) {
        k->result->kept++;
        return true;
    }
    /* Any folder may hold a player image, so a game that takes them has every one walked. */
    bool walked = desc->is_player_image || shimmy_path_holds_preserved(child_rel, kept, kept_count);
    if (is_dir && walked) {
        remove_except(k->plan, child, child_rel, k->result);
        return true;
    }
    char err[CHILD_CAUSE_BYTES];
    if (shimmy_fs_remove_tree(child, err, sizeof err)) {
        k->result->removed++;
    } else {
        note_failure(k->result, "cannot remove", child);
    }
    return true;
}

/** Removes everything in dir except the kept paths. */
static void remove_except(const ShimmyUninstallPlan *p, const char *dir, const char *rel, ShimmyUninstallResult *r)
{
    KeepWalk k = {p, dir, rel, r};
    size_t kept = r->kept;
    size_t failed = r->failed;
    if (!shimmy_fs_list(dir, keep_walk_entry, &k)) {
        note_failure(r, "cannot list", dir);
        return;
    }
    /* A folder left empty goes too. A folder still holding kept data stays. */
    if (!shimmy_fs_remove_empty_dir(dir) && r->kept == kept && r->failed == failed) {
        note_failure(r, "cannot remove folder", dir);
    }
}

/** Whether a folder holds anything. */
typedef struct {
    bool any;
} EmptyProbe;

/** Stops at the first name of a folder. */
static bool probe_entry(const char *name, bool is_dir, void *userdata)
{
    (void)name;
    (void)is_dir;
    ((EmptyProbe *)userdata)->any = true;
    return false;
}

/** Removes a folder only when nothing is left in it. */
static void remove_if_empty(const char *path)
{
    EmptyProbe probe = {false};
    if (shimmy_fs_is_dir(path) && shimmy_fs_list(path, probe_entry, &probe) && !probe.any) {
        shimmy_fs_remove_empty_dir(path);
    }
}

/** Removes a path and everything under it. A link goes and its target stays. */
static void remove_whole(const char *path, ShimmyUninstallResult *result)
{
    char err[CHILD_CAUSE_BYTES];
    if (shimmy_fs_remove_tree(path, err, sizeof err)) {
        result->removed++;
    } else {
        note_failure(result, err, path);
    }
}

/** Carries out one item of a plan. */
static void execute_item(const ShimmyUninstallPlan *plan, const ShimmyUninstallItem *it, ShimmyUninstallResult *result)
{
    switch (it->action) {
    case SHIMMY_UNINSTALL_REMOVE_TREE:
        remove_whole(it->path, result);
        break;
    case SHIMMY_UNINSTALL_REMOVE_TREE_KEEP:
        /* With no named path to keep, a linked folder is only unlinked, so its target is untouched. */
        if (!plan->preserved_count && shimmy_fs_is_link(it->path)) {
            remove_whole(it->path, result);
        } else if (shimmy_fs_is_dir(it->path)) {
            remove_except(plan, it->path, "", result);
        }
        break;
    case SHIMMY_UNINSTALL_REMOVE_FILE:
        if (shimmy_fs_remove_file(it->path)) {
            result->removed++;
        } else {
            note_failure(result, "cannot remove file", it->path);
        }
        break;
    case SHIMMY_UNINSTALL_REMOVE_IF_EMPTY:
        remove_if_empty(it->path);
        break;
    case SHIMMY_UNINSTALL_KEEP:
        break;
    }
}

bool shimmy_uninstall_execute(const ShimmyUninstallPlan *plan, ShimmyUninstallResult *result)
{
    if (!plan || !result) {
        return false;
    }
    memset(result, 0, sizeof *result);
    for (size_t i = 0; i < plan->item_count; ++i) {
        execute_item(plan, &plan->items[i], result);
    }
    return result->failed == 0;
}

/* ---- command line ---- */

/** Stores the --install-dir folder. */
static bool take_install_dir(ShimmyUninstallArgs *args, const char *dir, char *err, size_t err_cap)
{
    int n = snprintf(args->install_dir, sizeof args->install_dir, "%s", dir);
    if (n < 0 || (size_t)n >= sizeof args->install_dir) {
        set_err(err, err_cap, "uninstall: the --install-dir folder is too long");
        return false;
    }
    return true;
}

/** The command line being read and what it said about user data. */
typedef struct {
    int argc;
    char **argv;
    int at;
    bool keep;
    bool remove_all;
} Parse;

/** Takes a flag that stands alone. */
static bool take_switch(Parse *parse, const char *a, ShimmyUninstallArgs *args)
{
    if (strcmp(a, "--uninstall") == 0) {
        args->uninstall = true;
    } else if (strcmp(a, "--silent") == 0) {
        args->silent = true;
    } else if (strcmp(a, "--keep-user-data") == 0) {
        parse->keep = true;
    } else if (strcmp(a, "--remove-everything") == 0) {
        parse->remove_all = true;
    } else {
        return false;
    }
    return true;
}

/** Takes the --install-dir folder, joined with "=" or in the next argument. */
static bool take_folder(Parse *parse, const char *a, ShimmyUninstallArgs *args, char *err, size_t err_cap)
{
    size_t joined = sizeof k_install_dir_flag - 1;
    if (strncmp(a, k_install_dir_flag, joined) == 0 && a[joined]) {
        return take_install_dir(args, a + joined, err, err_cap);
    }
    if (strcmp(a, "--install-dir") != 0) {
        shimmy_format_clip(err, err_cap, "uninstall: unknown argument %.200s", a);
        return false;
    }
    int next = parse->at + 1;
    if (next >= parse->argc || !parse->argv[next] || !parse->argv[next][0]) {
        set_err(err, err_cap, "uninstall: --install-dir needs a folder");
        return false;
    }
    parse->at = next;
    return take_install_dir(args, parse->argv[next], err, err_cap);
}

/** Checks the flags against each other once --uninstall was asked for. */
static bool settle_choice(const Parse *parse, ShimmyUninstallArgs *args, char *err, size_t err_cap)
{
    if (parse->keep && parse->remove_all) {
        set_err(err, err_cap, "uninstall: choose --keep-user-data or --remove-everything, not both");
        return false;
    }
    args->choice_given = parse->keep || parse->remove_all;
    args->choice = parse->remove_all ? SHIMMY_UNINSTALL_REMOVE_EVERYTHING : SHIMMY_UNINSTALL_KEEP_USER_DATA;
    if (args->silent && !args->choice_given) {
        set_err(err, err_cap, "uninstall: --silent needs --keep-user-data or --remove-everything");
        return false;
    }
    return true;
}

bool shimmy_uninstall_parse_args(int argc, char **argv, ShimmyUninstallArgs *args, char *err, size_t err_cap)
{
    if (!args) {
        return false;
    }
    memset(args, 0, sizeof *args);
    Parse parse = {argc, argv, 1, false, false};
    for (; parse.at < argc && argv; ++parse.at) {
        const char *a = argv[parse.at];
        if (!a || take_switch(&parse, a, args)) {
            continue;
        }
        if (!take_folder(&parse, a, args, err, err_cap)) {
            return false;
        }
    }
    if (!args->uninstall) {
        memset(args, 0, sizeof *args);
        return true;
    }
    return settle_choice(&parse, args, err, err_cap);
}

/** Writes the full path of a folder named relative to the current one. */
static bool absolute_path(const char *in, char *out, size_t cap)
{
    if (is_absolute(in)) {
        return shimmy_format(out, cap, "%s", in);
    }
#if defined(_WIN32)
    wchar_t win[LONG_PATH_CHARS];
    wchar_t wout[LONG_PATH_CHARS];
    if (MultiByteToWideChar(CP_UTF8, 0, in, -1, win, LONG_PATH_CHARS) <= 0 ||
        !GetFullPathNameW(win, LONG_PATH_CHARS, wout, NULL)) {
        return false;
    }
    return WideCharToMultiByte(CP_UTF8, 0, wout, -1, out, (int)cap, NULL, NULL) > 0;
#else
    char cwd[SHIMMY_PATHS_MAX];
    if (!getcwd(cwd, sizeof cwd)) {
        return false;
    }
    return shimmy_fs_join(out, cap, cwd, in);
#endif
}

/** Tells whether the command line holds a flag. */
static bool has_flag(int argc, char **argv, const char *flag)
{
    for (int i = 1; i < argc && argv; ++i) {
        if (argv[i] && strcmp(argv[i], flag) == 0) {
            return true;
        }
    }
    return false;
}

#if defined(_WIN32)
/** Writes the command line of the temp folder copy, with the same choices. */
static bool relaunch_command(const ShimmyUninstallArgs *args, const wchar_t *copy, const wchar_t *wdir, wchar_t *cmd)
{
    const wchar_t *silent = args->silent ? L" --silent" : L"";
    const wchar_t *choice = L"";
    if (args->choice_given) {
        bool all = args->choice == SHIMMY_UNINSTALL_REMOVE_EVERYTHING;
        choice = all ? L" --remove-everything" : L" --keep-user-data";
    }
    int cmd_len = _snwprintf(cmd, COMMAND_CHARS, L"\"%ls\" --uninstall --install-dir \"%ls\"%ls%ls", copy, wdir,
                             silent, choice);
    return cmd_len >= 0 && cmd_len < COMMAND_CHARS;
}

/** Copies the running executable into the temp folder under a name of this process. */
static bool copy_to_temp(const ShimmyGameDescriptor *desc, const wchar_t *temp_dir, wchar_t *copy)
{
    wchar_t self[LONG_PATH_CHARS];
    wchar_t wid[WIDE_ID_CHARS];
    if (!GetModuleFileNameW(NULL, self, LONG_PATH_CHARS) ||
        MultiByteToWideChar(CP_UTF8, 0, desc->id, -1, wid, WIDE_ID_CHARS) <= 0) {
        return false;
    }
    int copy_len = _snwprintf(copy, COPY_PATH_CHARS, L"%ls%ls-uninstall-%u.exe", temp_dir, wid,
                              (unsigned)GetCurrentProcessId());
    return copy_len >= 0 && copy_len < COPY_PATH_CHARS && CopyFileW(self, copy, FALSE);
}

/** Windows cannot delete a running executable. When the uninstaller runs from inside the install
 * folder it starts a copy of itself from the temp folder with the same choices and exits. The copy
 * is a few hundred kilobytes and the OS temp cleanup removes it. */
static int relaunch_from_temp(const ShimmyGameDescriptor *desc, const ShimmyUninstallArgs *args, const char *install_dir)
{
    wchar_t temp_dir[MAX_PATH];
    wchar_t copy[COPY_PATH_CHARS];
    wchar_t wdir[LONG_PATH_CHARS];
    wchar_t cmd[COMMAND_CHARS];
    if (!GetTempPathW(MAX_PATH, temp_dir) ||
        MultiByteToWideChar(CP_UTF8, 0, install_dir, -1, wdir, LONG_PATH_CHARS) <= 0) {
        return 1;
    }
    if (!copy_to_temp(desc, temp_dir, copy) || !relaunch_command(args, copy, wdir, cmd)) {
        return 1;
    }
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof si);
    memset(&pi, 0, sizeof pi);
    si.cb = sizeof si;
    if (!CreateProcessW(copy, cmd, NULL, NULL, FALSE, 0, NULL, temp_dir, &si, &pi)) {
        return 1;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 0;
}
#endif

/** Writes the folder to uninstall: the one on the command line, else that of the running program. */
static bool target_folder(const ShimmyUninstallArgs *args, char *install_dir, size_t cap)
{
    if (args->install_dir[0]) {
        /* A relative folder on the command line means relative to the current folder. */
        if (!absolute_path(args->install_dir, install_dir, cap)) {
            (void)fprintf(stderr, "uninstall: cannot resolve %s\n", args->install_dir);
            return false;
        }
    } else if (!shimmy_paths_binary_dir(install_dir, cap)) {
        (void)fprintf(stderr, "uninstall: cannot read the running executable folder\n");
        return false;
    }
    /* A trailing backslash would escape the closing quote of the relaunch command line. */
    shimmy_fs_strip_seps(install_dir);
    return true;
}

/** Plans, removes and reports without a window. */
static int uninstall_silently(const ShimmyGameDescriptor *desc, const ShimmyPaths *paths, const ShimmyPathEnv *env,
                              ShimmyUninstallChoice choice)
{
    char err[MAIN_CAUSE_BYTES];
    err[0] = '\0';
    ShimmyUninstallEnv uenv;
    memset(&uenv, 0, sizeof uenv);
    uenv.path_env = *env;
    ShimmyUninstallPlan *plan = (ShimmyUninstallPlan *)malloc(sizeof *plan);
    if (!plan) {
        return 1;
    }
    int rc = 1;
    if (!shimmy_uninstall_plan(desc, paths, choice, &uenv, plan, err, sizeof err)) {
        (void)fprintf(stderr, k_line, err);
    } else {
        ShimmyUninstallResult result;
        bool ok = shimmy_uninstall_execute(plan, &result);
        const char *title = desc->title ? desc->title : desc->id;
        const char *version = desc->version ? desc->version : "";
        printf("%s %s uninstall (%s, %s): removed %zu, kept %zu, failed %zu\n", title, version,
               shimmy_install_mode_name(paths->mode), shimmy_uninstall_choice_name(choice), result.removed, result.kept,
               result.failed);
        if (!ok) {
            (void)fprintf(stderr, "uninstall: %s\n", result.first_error);
        }
        rc = ok ? 0 : 1;
    }
    free(plan);
    return rc;
}

int shimmy_uninstall_main(const ShimmyGameDescriptor *desc, int argc, char **argv)
{
    if (!has_flag(argc, argv, "--uninstall")) {
        return -1;
    }
    ShimmyUninstallArgs args;
    char err[MAIN_CAUSE_BYTES];
    err[0] = '\0';
    if (!desc || !shimmy_uninstall_parse_args(argc, argv, &args, err, sizeof err)) {
        (void)fprintf(stderr, k_line, err[0] ? err : "uninstall: missing descriptor");
        return EXIT_BAD_ARGUMENTS;
    }
    char install_dir[SHIMMY_PATHS_MAX];
    if (!target_folder(&args, install_dir, sizeof install_dir)) {
        return 1;
    }
#if defined(_WIN32)
    char self[SHIMMY_PATHS_MAX];
    if (shimmy_paths_binary_path(self, sizeof self) && shimmy_fs_path_within(self, install_dir)) {
        if (relaunch_from_temp(desc, &args, install_dir) == 0) {
            return 0;
        }
        (void)fprintf(stderr, "uninstall: cannot start the uninstaller from the temp folder\n");
        return 1;
    }
#endif
    ShimmyPathEnv env;
    shimmy_paths_env_current(&env);
    ShimmyPaths paths;
    if (!shimmy_paths_resolve_with(desc, install_dir, &env, &paths, err, sizeof err)) {
        (void)fprintf(stderr, k_line, err);
        return 1;
    }
    if (!args.silent) {
        return shimmy_uninstall_run_gui_choice(desc, &paths, args.choice);
    }
    return uninstall_silently(desc, &paths, &env, args.choice);
}
