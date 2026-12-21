/* SPDX-License-Identifier: MIT */
#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "shimmy/firstrun.h"

#include "shimmy/desktop.h"
#include "shimmy_fs.h"

#include <ctype.h>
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

static void set_err(char *err, size_t cap, const char *fmt, const char *a)
{
    if (!err || !cap)
        return;
    /* A long path is clipped so the message always fits the caller's buffer. */
    char clipped[256];
    size_t n = a ? strlen(a) : 0;
    if (n >= sizeof clipped)
        n = sizeof clipped - 1;
    if (n)
        memcpy(clipped, a, n);
    clipped[n] = '\0';
    snprintf(err, cap, fmt, clipped);
}

static bool has_text(const char *s)
{
    return s && s[0];
}

static unsigned long current_pid(void)
{
#if defined(_WIN32)
    return (unsigned long)GetCurrentProcessId();
#else
    return (unsigned long)getpid();
#endif
}

bool shimmy_firstrun_has_display(void)
{
#if defined(_WIN32)
    return true;
#elif defined(__ANDROID__)
    return false;
#else
    return has_text(getenv("DISPLAY")) || has_text(getenv("WAYLAND_DISPLAY"));
#endif
}

const char *shimmy_firstrun_root(const ShimmyPaths *paths)
{
    if (!paths)
        return "";
    return paths->source == SHIMMY_USER_ROOT_PORTABLE ? paths->install_dir : paths->user_dir;
}

/* ---- media filter and scan ------------------------------------------------------------- */

static bool ends_with_nocase(const char *name, const char *suffix)
{
    size_t n = strlen(name);
    size_t m = strlen(suffix);
    if (m > n)
        return false;
    for (size_t i = 0; i < m; ++i) {
        if (tolower((unsigned char)name[n - m + i]) != tolower((unsigned char)suffix[i]))
            return false;
    }
    return true;
}

/* Matches name against a semicolon list such as "*.chd;*.iso". NULL or empty matches every name. */
static bool name_matches_filter(const char *name, const char *filter)
{
    if (!has_text(filter))
        return true;
    const char *p = filter;
    while (*p) {
        const char *end = strchr(p, ';');
        size_t len = end ? (size_t)(end - p) : strlen(p);
        char pat[128];
        if (len > 0 && len < sizeof pat) {
            memcpy(pat, p, len);
            pat[len] = '\0';
            if (strcmp(pat, "*") == 0 || strcmp(pat, "*.*") == 0)
                return true;
            if (pat[0] == '*' ? ends_with_nocase(name, pat + 1) : ends_with_nocase(name, pat) && strlen(name) == len)
                return true;
        }
        if (!end)
            break;
        p = end + 1;
    }
    return false;
}

typedef struct {
    char **names;
    size_t count;
    size_t cap;
    const char *filter;
    bool failed;
} NameList;

static bool collect_name(const char *name, bool is_dir, void *userdata)
{
    NameList *list = (NameList *)userdata;
    if (is_dir || name[0] == '.' || !name_matches_filter(name, list->filter))
        return true;
    if (list->count == list->cap) {
        size_t cap = list->cap ? list->cap * 2 : 16;
        char **grown = (char **)realloc(list->names, cap * sizeof *grown);
        if (!grown) {
            list->failed = true;
            return false;
        }
        list->names = grown;
        list->cap = cap;
    }
    char *copy = (char *)malloc(strlen(name) + 1);
    if (!copy) {
        list->failed = true;
        return false;
    }
    strcpy(copy, name);
    list->names[list->count++] = copy;
    return true;
}

static int compare_names(const void *a, const void *b)
{
    return strcmp(*(char *const *)a, *(char *const *)b);
}

static bool validate_media(const ShimmyGameDescriptor *desc, const char *path, char *key, size_t key_cap,
                           char *err, size_t err_cap)
{
    char label[SHIMMY_EDITION_LABEL_MAX] = {0};
    if (key_cap)
        key[0] = '\0';
    if (!desc->validate_media) {
        set_err(err, err_cap, "first run: the game has no media validator%s", "");
        return false;
    }
    return desc->validate_media(path, key, key_cap, label, sizeof label, err, err_cap, desc->userdata);
}

/* Finds the first valid media file directly inside dir, in name order. */
static bool scan_dir(const ShimmyGameDescriptor *desc, const char *dir, char *out, size_t out_cap, char *key,
                     size_t key_cap)
{
    if (!has_text(dir) || !shimmy_fs_is_dir(dir))
        return false;
    NameList list = {NULL, 0, 0, desc->media_filter, false};
    shimmy_fs_list(dir, collect_name, &list);
    bool found = false;
    if (!list.failed && list.count > 1)
        qsort(list.names, list.count, sizeof *list.names, compare_names);
    for (size_t i = 0; i < list.count && !found && !list.failed; ++i) {
        char path[SHIMMY_PATHS_MAX];
        char err[256];
        if (!shimmy_fs_join(path, sizeof path, dir, list.names[i]) || shimmy_fs_is_dir(path))
            continue;
        if (validate_media(desc, path, key, key_cap, err, sizeof err)) {
            snprintf(out, out_cap, "%s", path);
            found = true;
        }
    }
    for (size_t i = 0; i < list.count; ++i)
        free(list.names[i]);
    free(list.names);
    return found;
}

/* ---- atomic extraction ------------------------------------------------------------------ */

typedef struct {
    const char *src;
    const char *dst;
    bool ok;
} CopyJob;

static bool copy_tree(const char *src, const char *dst, char *err, size_t err_cap);

static bool copy_entry(const char *name, bool is_dir, void *userdata)
{
    CopyJob *job = (CopyJob *)userdata;
    char from[SHIMMY_PATHS_MAX];
    char to[SHIMMY_PATHS_MAX];
    (void)is_dir;
    if (!shimmy_fs_join(from, sizeof from, job->src, name) || !shimmy_fs_join(to, sizeof to, job->dst, name) ||
        !copy_tree(from, to, NULL, 0))
        job->ok = false;
    return job->ok;
}

/* Copies a file or a folder tree. Parent folders of dst are made. */
static bool copy_tree(const char *src, const char *dst, char *err, size_t err_cap)
{
    char text[256] = {0};
    if (shimmy_fs_is_dir(src)) {
        if (!shimmy_desktop_mkdir_p(dst, text, sizeof text)) {
            set_err(err, err_cap, "first run: cannot create %s", dst);
            return false;
        }
        CopyJob job = {src, dst, true};
        shimmy_fs_list(src, copy_entry, &job);
        if (!job.ok)
            set_err(err, err_cap, "first run: cannot copy %s", src);
        return job.ok;
    }
    uint8_t *data = NULL;
    size_t size = 0;
    char parent[SHIMMY_PATHS_MAX];
    snprintf(parent, sizeof parent, "%s", dst);
    char *slash = strrchr(parent, '/');
#if defined(_WIN32)
    char *back = strrchr(parent, '\\');
    if (back && (!slash || back > slash))
        slash = back;
#endif
    if (slash) {
        *slash = '\0';
        if (!shimmy_desktop_mkdir_p(parent, text, sizeof text)) {
            set_err(err, err_cap, "first run: cannot create %s", parent);
            return false;
        }
    }
    if (!shimmy_fs_read_all(src, (size_t)1 << 30, &data, &size)) {
        /* An empty file has no bytes to read and still copies as an empty file. */
        data = NULL;
        size = 0;
    }
    bool ok = shimmy_fs_write(dst, data ? (const void *)data : (const void *)"", size, text, sizeof text);
    free(data);
    if (!ok)
        set_err(err, err_cap, "first run: cannot write %s", dst);
    return ok;
}

static void copy_preserved(const ShimmyGameDescriptor *desc, const char *from_dir, const char *to_dir)
{
    for (size_t i = 0; i < desc->preserved_user_path_count; ++i) {
        const char *rel = desc->preserved_user_paths[i];
        char from[SHIMMY_PATHS_MAX];
        char to[SHIMMY_PATHS_MAX];
        if (!has_text(rel) || !shimmy_fs_join(from, sizeof from, from_dir, rel) ||
            !shimmy_fs_join(to, sizeof to, to_dir, rel) || !shimmy_fs_exists(from))
            continue;
        copy_tree(from, to, NULL, 0);
    }
}

static const char *edition_for(const ShimmyGameDescriptor *desc, const char *key)
{
    return (desc->editions && desc->edition_count > 0 && has_text(key)) ? key : NULL;
}

/* Extracts source into root. An edition lands in root/<edition> by swapping a finished staging
 * folder in. Without editions the staged files are copied over root and preserved paths stay. */
static bool extract_atomic(const ShimmyGameDescriptor *desc, const char *root, const char *source,
                           const char *key, char *err, size_t err_cap)
{
    char text[256] = {0};
    char stage[SHIMMY_PATHS_MAX];
    char dest[SHIMMY_PATHS_MAX];
    char backup[SHIMMY_PATHS_MAX];
    const char *edition = edition_for(desc, key);

    if (!desc->extract_media_set && !desc->extract_media) {
        set_err(err, err_cap, "first run: the game has no media extractor%s", "");
        return false;
    }
    if (!shimmy_desktop_mkdir_p(root, text, sizeof text)) {
        set_err(err, err_cap, "first run: cannot create %s", root);
        return false;
    }
    char stage_name[64];
    snprintf(stage_name, sizeof stage_name, ".shimmy-stage-%lu", current_pid());
    char backup_name[64];
    snprintf(backup_name, sizeof backup_name, ".shimmy-previous-%lu", current_pid());
    if (!shimmy_fs_join(stage, sizeof stage, root, stage_name) ||
        !shimmy_fs_join(backup, sizeof backup, root, backup_name) ||
        !(edition ? shimmy_fs_join(dest, sizeof dest, root, edition) : (snprintf(dest, sizeof dest, "%s", root) > 0))) {
        set_err(err, err_cap, "first run: path is too long under %s", root);
        return false;
    }
    char clean[256];
    shimmy_fs_remove_tree(stage, clean, sizeof clean);
    shimmy_fs_remove_tree(backup, clean, sizeof clean);
    if (!shimmy_desktop_mkdir_p(stage, text, sizeof text)) {
        set_err(err, err_cap, "first run: cannot create staging folder: %s", text);
        return false;
    }

    char cause[256] = {0};
    bool ok;
    if (desc->extract_media_set) {
        const char *paths[1] = {source};
        ok = desc->extract_media_set(paths, 1, stage, NULL, NULL, cause, sizeof cause, desc->userdata);
    } else {
        ok = desc->extract_media(source, stage, edition, NULL, NULL, cause, sizeof cause, desc->userdata);
    }
    if (!ok) {
        set_err(err, err_cap, "first run: extraction failed: %s", cause[0] ? cause : "unknown error");
        shimmy_fs_remove_tree(stage, clean, sizeof clean);
        return false;
    }
    if (has_text(desc->version)) {
        char ver_path[SHIMMY_PATHS_MAX];
        char line[160];
        int n = snprintf(line, sizeof line, "%s\n", desc->version);
        if (!shimmy_fs_join(ver_path, sizeof ver_path, stage, "version.txt") || n <= 0 ||
            !shimmy_fs_write(ver_path, line, (size_t)n, text, sizeof text)) {
            set_err(err, err_cap, "first run: cannot write version.txt: %s", text);
            shimmy_fs_remove_tree(stage, clean, sizeof clean);
            return false;
        }
    }

    if (!edition) {
        ok = shimmy_desktop_install_staged(stage, root, desc->preserved_user_paths, desc->preserved_user_path_count,
                                           cause, sizeof cause);
        shimmy_fs_remove_tree(stage, clean, sizeof clean);
        if (!ok)
            set_err(err, err_cap, "first run: cannot apply extracted files: %s", cause);
        return ok;
    }

    bool moved_old = false;
    if (shimmy_fs_exists(dest)) {
        if (!shimmy_fs_is_dir(dest) || !shimmy_fs_rename(dest, backup)) {
            set_err(err, err_cap, "first run: cannot replace %s", dest);
            shimmy_fs_remove_tree(stage, clean, sizeof clean);
            return false;
        }
        moved_old = true;
        copy_preserved(desc, backup, stage);
    }
    if (!shimmy_fs_rename(stage, dest)) {
        if (moved_old)
            shimmy_fs_rename(backup, dest);
        shimmy_fs_remove_tree(stage, clean, sizeof clean);
        set_err(err, err_cap, "first run: cannot move extracted files into %s", dest);
        return false;
    }
    if (moved_old)
        shimmy_fs_remove_tree(backup, clean, sizeof clean);
    return true;
}

/* ---- wizard ------------------------------------------------------------------------------ */

static bool g_wizard_launch;

static bool wizard_launch_hook(const ShimmyGameDescriptor *desc, const char *install_dir, const char *binary_path,
                               char *err, size_t err_cap, void *userdata)
{
    (void)desc;
    (void)install_dir;
    (void)binary_path;
    (void)err;
    (void)err_cap;
    (void)userdata;
    g_wizard_launch = true;
    return true;
}

static int default_gui(const ShimmyGameDescriptor *desc)
{
#if defined(SHIMMY_HAS_GUI)
    return shimmy_run_gui(desc);
#else
    (void)desc;
    return 1;
#endif
}

/* ---- ensure ------------------------------------------------------------------------------ */

static ShimmyFirstRunStatus fail(ShimmyFirstRunResult *r, const char *msg)
{
    snprintf(r->err, sizeof r->err, "%s", msg);
    r->status = SHIMMY_FIRSTRUN_ERROR;
    return r->status;
}

static ShimmyFirstRunStatus finish_extract(const ShimmyGameDescriptor *desc, const ShimmyFirstRunOptions *opts,
                                           ShimmyFirstRunResult *r, const char *source, const char *key)
{
    snprintf(r->source, sizeof r->source, "%s", source);
    if (!extract_atomic(desc, r->root, source, key, r->err, sizeof r->err)) {
        r->status = SHIMMY_FIRSTRUN_ERROR;
        return r->status;
    }
    if (!opts->ready(r->root, r->ready_dir, sizeof r->ready_dir, opts->ready_userdata))
        return fail(r, "first run: the extracted files are missing boot data");
    r->status = SHIMMY_FIRSTRUN_EXTRACTED;
    r->launch = true;
    return r->status;
}

ShimmyFirstRunStatus shimmy_firstrun_ensure(const ShimmyGameDescriptor *desc, const ShimmyFirstRunOptions *opts,
                                            ShimmyFirstRunResult *result)
{
    if (!result)
        return SHIMMY_FIRSTRUN_ERROR;
    memset(result, 0, sizeof *result);
    if (!desc || !opts || !opts->ready)
        return fail(result, "first run: missing descriptor or ready callback");

    ShimmyPathEnv env_now;
    const ShimmyPathEnv *env = opts->env;
    if (!env) {
        shimmy_paths_env_current(&env_now);
        env = &env_now;
    }
    char install_dir[SHIMMY_PATHS_MAX];
    if (has_text(opts->install_dir))
        snprintf(install_dir, sizeof install_dir, "%s", opts->install_dir);
    else if (!shimmy_paths_binary_dir(install_dir, sizeof install_dir))
        return fail(result, "first run: cannot find the folder holding the game binary");
    char cause[256] = {0};
    if (!shimmy_paths_resolve_user_with(desc, install_dir, opts->user_dir_override, env, &result->paths, cause,
                                        sizeof cause)) {
        snprintf(result->err, sizeof result->err, "%s", cause);
        result->status = SHIMMY_FIRSTRUN_ERROR;
        return result->status;
    }
    snprintf(result->root, sizeof result->root, "%s", shimmy_firstrun_root(&result->paths));

    const bool explicit_media = has_text(opts->media_path);
    if (!(explicit_media && opts->media_force) &&
        opts->ready(result->root, result->ready_dir, sizeof result->ready_dir, opts->ready_userdata)) {
        result->status = SHIMMY_FIRSTRUN_READY;
        result->launch = true;
        return result->status;
    }

    char key[SHIMMY_EDITION_KEY_MAX] = {0};
    const char *chosen = explicit_media ? opts->media_path : NULL;
    if (!chosen && has_text(opts->media_env)) {
        const char *value = getenv(opts->media_env);
        if (has_text(value))
            chosen = value;
    }
    if (chosen) {
        if (!validate_media(desc, chosen, key, sizeof key, cause, sizeof cause)) {
            snprintf(result->err, sizeof result->err, "%s", cause[0] ? cause : "first run: the media is not valid");
            result->status = SHIMMY_FIRSTRUN_ERROR;
            return result->status;
        }
        return finish_extract(desc, opts, result, chosen, key);
    }

    char found[SHIMMY_PATHS_MAX];
    bool have = scan_dir(desc, result->root, found, sizeof found, key, sizeof key);
    for (size_t i = 0; !have && i < opts->extra_scan_dir_count; ++i)
        have = scan_dir(desc, opts->extra_scan_dirs[i], found, sizeof found, key, sizeof key);
    if (have)
        return finish_extract(desc, opts, result, found, key);

    bool display = opts->display == SHIMMY_FIRSTRUN_DISPLAY_YES ||
                   (opts->display == SHIMMY_FIRSTRUN_DISPLAY_AUTO && shimmy_firstrun_has_display());
    bool have_gui = opts->gui_runner != NULL;
#if defined(SHIMMY_HAS_GUI)
    have_gui = true;
#endif
    if (display && have_gui) {
        ShimmyGameDescriptor wizard = *desc;
        wizard.first_run_dir = result->root;
        wizard.launch_game = wizard_launch_hook;
        g_wizard_launch = false;
        int rc = opts->gui_runner ? opts->gui_runner(&wizard) : default_gui(&wizard);
        if (rc == 0 &&
            opts->ready(result->root, result->ready_dir, sizeof result->ready_dir, opts->ready_userdata)) {
            result->status = SHIMMY_FIRSTRUN_WIZARD;
            result->launch = g_wizard_launch;
            return result->status;
        }
        if (rc == 0) {
            snprintf(result->err, sizeof result->err, "first run: the setup window closed without extracting");
            result->status = SHIMMY_FIRSTRUN_CANCELLED;
        } else {
            snprintf(result->err, sizeof result->err, "first run: the setup window failed to open");
            result->status = SHIMMY_FIRSTRUN_NO_MEDIA;
        }
        return result->status;
    }

    snprintf(result->err, sizeof result->err, "first run: no valid game media found in %.400s", result->root);
    result->status = SHIMMY_FIRSTRUN_NO_MEDIA;
    return result->status;
}
