/* SPDX-License-Identifier: MIT */
#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "shimmy/firstrun.h"

#include "shimmy/desktop.h"
#include "shimmy/manifest.h"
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

static const char *edition_for(const ShimmyGameDescriptor *desc, const char *key)
{
    return (desc->editions && desc->edition_count > 0 && has_text(key)) ? key : NULL;
}

/* Extracts source into root/packs/<edition> and records the pack in install-manifest.json. The
 * finished folder swaps in, so a failed run never damages an earlier install, a replaced pack
 * leaves no old files behind and nothing under user/ is touched. A game with no edition table
 * extracts into the default pack. */
static bool extract_atomic(const ShimmyGameDescriptor *desc, const char *root, const char *source,
                           const char *key, char *err, size_t err_cap)
{
    char text[256] = {0};
    char stage[SHIMMY_PATHS_MAX];
    const char *edition = edition_for(desc, key);
    const char *pack_key = edition ? edition : SHIMMY_DEFAULT_PACK_KEY;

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
    if (!shimmy_fs_join(stage, sizeof stage, root, stage_name)) {
        set_err(err, err_cap, "first run: path is too long under %s", root);
        return false;
    }
    char clean[256];
    shimmy_fs_remove_tree(stage, clean, sizeof clean);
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

    char sha[SHIMMY_SHA256_HEX_LEN + 1];
    if (!shimmy_manifest_sha256_file(source, sha, sizeof sha))
        sha[0] = '\0';

    ShimmyManifest m;
    shimmy_manifest_init(&m);
    if (shimmy_manifest_load(root, &m, cause, sizeof cause) == SHIMMY_MANIFEST_INVALID)
        shimmy_manifest_init(&m);
    ok = shimmy_manifest_install_pack(root, &m, stage, pack_key, sha, shimmy_pack_schema_version(desc), cause,
                                      sizeof cause);
    shimmy_fs_remove_tree(stage, clean, sizeof clean);
    if (!ok) {
        shimmy_manifest_free(&m);
        set_err(err, err_cap, "first run: cannot apply extracted files: %s", cause);
        return false;
    }

    /* Bucket (a): version.txt, the executable when it sits in the root, and the portable marker. */
    if (has_text(desc->version)) {
        char ver_path[SHIMMY_PATHS_MAX];
        char line[160];
        int n = snprintf(line, sizeof line, "%s\n", desc->version);
        if (!shimmy_fs_join(ver_path, sizeof ver_path, root, "version.txt") || n <= 0 ||
            !shimmy_fs_write(ver_path, line, (size_t)n, text, sizeof text)) {
            shimmy_manifest_free(&m);
            set_err(err, err_cap, "first run: cannot write version.txt: %s", text);
            return false;
        }
    }
    const char *binary[3];
    char exe_rel[256] = {0};
    size_t binary_count = 0;
    char probe[SHIMMY_PATHS_MAX];
    if (shimmy_fs_join(probe, sizeof probe, root, "version.txt") && shimmy_fs_exists(probe))
        binary[binary_count++] = "version.txt";
    if (shimmy_fs_join(probe, sizeof probe, root, SHIMMY_PORTABLE_MARKER) && shimmy_fs_exists(probe))
        binary[binary_count++] = SHIMMY_PORTABLE_MARKER;
    char exe_path[SHIMMY_PATHS_MAX];
    if (shimmy_desktop_clean_binary_path(desc, root, exe_path, sizeof exe_path) && shimmy_fs_exists(exe_path)) {
        snprintf(exe_rel, sizeof exe_rel, "%s", exe_path + strlen(root) + 1);
        binary[binary_count++] = exe_rel;
    }
    snprintf(m.game_id, sizeof m.game_id, "%s", desc->id ? desc->id : "");
    snprintf(m.version, sizeof m.version, "%s", desc->version ? desc->version : "");
    m.portable = shimmy_fs_join(probe, sizeof probe, root, SHIMMY_PORTABLE_MARKER) && shimmy_fs_exists(probe);
    ok = shimmy_manifest_set_binary_files(&m, binary, binary_count) &&
         shimmy_manifest_save(root, &m, cause, sizeof cause);
    shimmy_manifest_free(&m);
    if (!ok)
        set_err(err, err_cap, "first run: cannot write the install manifest: %s", cause);
    return ok;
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

    /* The install manifest decides first. A pack at this build's pack_schema_version boots straight
     * in with no wizard. A schema bump or a missing pack falls through to extraction, which keeps
     * everything under user/. A root with no manifest at all is judged by the game's ready alone. */
    const bool explicit_media = has_text(opts->media_path);
    bool manifest_found = false;
    const bool manifest_ok = shimmy_manifest_ready(result->root, shimmy_pack_schema_version(desc), &manifest_found);
    if (!(explicit_media && opts->media_force) && (manifest_ok || !manifest_found) &&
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
        bool found_now = false;
        bool ok_now = shimmy_manifest_ready(result->root, shimmy_pack_schema_version(desc), &found_now);
        if (rc == 0 && (ok_now || !found_now) &&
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

    if (snprintf(result->err, sizeof result->err, "first run: no valid game media found in %.400s", result->root) < 0)
        result->err[0] = '\0';
    result->status = SHIMMY_FIRSTRUN_NO_MEDIA;
    return result->status;
}
