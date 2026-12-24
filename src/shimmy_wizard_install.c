/* SPDX-License-Identifier: MIT */
#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

/* The wizard install pipeline and its view of install-manifest.json. The state tracks which
 * editions are installed, which transition the next install makes and what the player is warned
 * about. The install itself changes only the three buckets the manifest names: it never touches
 * user/. */

#include "shimmy/wizard.h"
#include "shimmy/desktop.h"
#include "shimmy/manifest.h"
#include "shimmy/paths.h"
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

/* ---- media groups ----------------------------------------------------------------------- */

/* The media that become one pack. */
typedef struct {
    char key[SHIMMY_EDITION_KEY_MAX];
    const char *paths[SHIMMY_MAX_MEDIA_ITEMS];
    size_t path_count;
    char sha[SHIMMY_SHA256_HEX_LEN + 1];
} MediaGroup;

static bool has_editions(const ShimmyGameDescriptor *desc)
{
    return desc->editions && desc->edition_count > 0;
}

static MediaGroup *group_for(MediaGroup *groups, size_t *count, size_t cap, const char *key)
{
    for (size_t i = 0; i < *count; ++i) {
        if (strcmp(groups[i].key, key) == 0)
            return &groups[i];
    }
    if (*count >= cap)
        return NULL;
    MediaGroup *g = &groups[(*count)++];
    memset(g, 0, sizeof *g);
    snprintf(g->key, sizeof g->key, "%s", key);
    return g;
}

static void group_add(MediaGroup *g, const char *path)
{
    if (g && g->path_count < SHIMMY_MAX_MEDIA_ITEMS)
        g->paths[g->path_count++] = path;
}

/* Groups the chosen media by pack key. A game with an extract_media_set extractor takes the whole
 * set in one call, so the set is one pack. Otherwise each edition item is its own pack and items
 * with no edition share the default pack. Answers the group count. */
static size_t build_groups(const ShimmyWizardState *s, MediaGroup *groups, size_t cap)
{
    const ShimmyGameDescriptor *desc = s->desc;
    size_t count = 0;
    if (!desc || !s->media_valid)
        return 0;
    if (!desc->multi_media) {
        const char *key = (has_editions(desc) && s->edition_key[0]) ? s->edition_key : SHIMMY_DEFAULT_PACK_KEY;
        group_add(group_for(groups, &count, cap, key), s->media_path);
        return count;
    }
    if (desc->extract_media_set) {
        const char *key = (s->media_count == 1 && has_editions(desc) && s->media_items[0].edition_key[0])
                              ? s->media_items[0].edition_key
                              : SHIMMY_DEFAULT_PACK_KEY;
        MediaGroup *g = group_for(groups, &count, cap, key);
        for (size_t i = 0; g && i < s->media_count; ++i)
            group_add(g, s->media_items[i].path);
        return count;
    }
    for (size_t i = 0; i < s->media_count; ++i) {
        const ShimmyMediaItem *item = &s->media_items[i];
        const char *key = (has_editions(desc) && item->edition_key[0]) ? item->edition_key : SHIMMY_DEFAULT_PACK_KEY;
        group_add(group_for(groups, &count, cap, key), item->path);
    }
    return count;
}

/* One path hashes to its own SHA-256. Several hash the joined hashes in the order added. */
static bool group_hash(MediaGroup *g)
{
    g->sha[0] = '\0';
    if (g->path_count == 1)
        return shimmy_manifest_sha256_file(g->paths[0], g->sha, sizeof g->sha);
    char joined[SHIMMY_MAX_MEDIA_ITEMS * (SHIMMY_SHA256_HEX_LEN + 1) + 1];
    size_t n = 0;
    for (size_t i = 0; i < g->path_count; ++i) {
        char one[SHIMMY_SHA256_HEX_LEN + 1];
        if (!shimmy_manifest_sha256_file(g->paths[i], one, sizeof one))
            return false;
        n += (size_t)snprintf(joined + n, sizeof joined - n, "%s\n", one);
    }
    shimmy_manifest_sha256_bytes(joined, n, g->sha, sizeof g->sha);
    return true;
}

/* ---- installed editions ----------------------------------------------------------------- */

static void edition_row(ShimmyWizardState *s, const char *key, const char *label)
{
    if (s->edition_count >= SHIMMY_MAX_MEDIA_ITEMS)
        return;
    for (size_t i = 0; i < s->edition_count; ++i) {
        if (strcmp(s->editions[i].key, key) == 0)
            return;
    }
    ShimmyInstalledEdition *e = &s->editions[s->edition_count++];
    memset(e, 0, sizeof *e);
    snprintf(e->key, sizeof e->key, "%.*s", (int)sizeof e->key - 1, key);
    snprintf(e->label, sizeof e->label, "%.*s", (int)sizeof e->label - 1, label && label[0] ? label : key);
}

static void append_text(char *dst, size_t cap, const char *fmt, const char *a)
{
    size_t n = strlen(dst);
    if (n + 1 < cap)
        snprintf(dst + n, cap - n, fmt, a);
}

void shimmy_wizard_refresh_installed(ShimmyWizardState *state)
{
    if (!state || !state->desc)
        return;
    const ShimmyGameDescriptor *desc = state->desc;
    const uint32_t schema = shimmy_pack_schema_version(desc);

    char old_marks[SHIMMY_MAX_MEDIA_ITEMS][SHIMMY_EDITION_KEY_MAX];
    size_t old_mark_count = 0;
    for (size_t i = 0; i < state->edition_count; ++i) {
        if (state->editions[i].remove_requested)
            snprintf(old_marks[old_mark_count++], sizeof old_marks[0], "%s", state->editions[i].key);
    }

    ShimmyManifest m;
    shimmy_manifest_init(&m);
    char err[256] = {0};
    ShimmyManifestLoad loaded =
        state->install_dir[0] ? shimmy_manifest_load(state->install_dir, &m, err, sizeof err) : SHIMMY_MANIFEST_MISSING;
    state->manifest_found = loaded == SHIMMY_MANIFEST_LOADED;
    state->manifest_invalid = loaded == SHIMMY_MANIFEST_INVALID;

    MediaGroup groups[SHIMMY_MAX_MEDIA_ITEMS];
    size_t group_count = build_groups(state, groups, SHIMMY_MAX_MEDIA_ITEMS);
    const char *keys[SHIMMY_MAX_MEDIA_ITEMS];
    for (size_t i = 0; i < group_count; ++i)
        keys[i] = groups[i].key;

    state->edition_count = 0;
    if (has_editions(desc)) {
        for (size_t i = 0; i < desc->edition_count; ++i)
            edition_row(state, desc->editions[i].key, desc->editions[i].label);
    } else {
        edition_row(state, SHIMMY_DEFAULT_PACK_KEY, shimmy_display_title(desc));
    }
    for (size_t i = 0; i < m.pack_count; ++i)
        edition_row(state, m.packs[i].edition_key, m.packs[i].edition_key);
    for (size_t i = 0; i < group_count; ++i)
        edition_row(state, groups[i].key, groups[i].key);

    for (size_t i = 0; i < state->edition_count; ++i) {
        ShimmyInstalledEdition *e = &state->editions[i];
        const ShimmyManifestPack *p = shimmy_manifest_find_pack_const(&m, e->key);
        e->installed = p != NULL;
        e->compatible = p && p->pack_schema_version == schema;
        if (p)
            snprintf(e->media_sha256, sizeof e->media_sha256, "%s", p->media_sha256);
        for (size_t k = 0; k < group_count; ++k)
            e->supplied = e->supplied || strcmp(groups[k].key, e->key) == 0;
        for (size_t k = 0; e->installed && k < old_mark_count; ++k)
            e->remove_requested = e->remove_requested || strcmp(old_marks[k], e->key) == 0;
        e->action = e->installed ? SHIMMY_EDITION_REMOVE : SHIMMY_EDITION_ADD;
    }

    state->lifecycle = shimmy_manifest_classify(&m, keys, group_count, schema);
    state->code_only = state->lifecycle == SHIMMY_LIFECYCLE_CODE_ONLY && !state->media_valid;

    state->notice[0] = '\0';
    if (state->manifest_invalid)
        snprintf(state->notice, sizeof state->notice,
                 "The install record could not be read. It will be rebuilt and your saves stay untouched.");
    for (size_t i = 0; i < state->edition_count && !state->clean_reinstall; ++i) {
        const ShimmyInstalledEdition *e = &state->editions[i];
        if (e->installed && !e->compatible && !e->supplied && !e->remove_requested) {
            if (state->notice[0])
                append_text(state->notice, sizeof state->notice, "%s", " ");
            char line[320];
            snprintf(line, sizeof line,
                     "The %.100s edition was extracted by an older version and cannot run. Add its media to "
                     "upgrade it or remove it. Your saves are kept.",
                     e->label);
            append_text(state->notice, sizeof state->notice, "%s", line);
        }
    }
    shimmy_manifest_free(&m);
}

bool shimmy_wizard_set_edition_removal(ShimmyWizardState *state, const char *key, bool remove)
{
    if (!state || !key)
        return false;
    for (size_t i = 0; i < state->edition_count; ++i) {
        ShimmyInstalledEdition *e = &state->editions[i];
        if (strcmp(e->key, key) == 0) {
            if (!e->installed)
                return false;
            e->remove_requested = remove;
            shimmy_wizard_refresh_installed(state);
            return true;
        }
    }
    return false;
}

void shimmy_wizard_set_clean_reinstall(ShimmyWizardState *state, bool clean)
{
    if (!state)
        return;
    state->clean_reinstall = clean;
    shimmy_wizard_refresh_installed(state);
}

bool shimmy_wizard_code_only_available(const ShimmyWizardState *state)
{
    return state && state->code_only;
}

const ShimmyInstalledEdition *shimmy_wizard_find_edition(const ShimmyWizardState *state, const char *key)
{
    for (size_t i = 0; state && key && i < state->edition_count; ++i) {
        if (strcmp(state->editions[i].key, key) == 0)
            return &state->editions[i];
    }
    return NULL;
}

/* ---- install ---------------------------------------------------------------------------- */

typedef struct {
    ShimmyWizardState *state;
    ShimmyProgressFn cb;
    void *userdata;
    int extract_base; /* Overall percent where the current extractor's 0 lands. */
    int extract_span; /* Overall percent the current extractor's 0..100 covers. */
} WizardProgressBridge;

static void report_progress(WizardProgressBridge *bridge, int percent, const char *stage)
{
    if (percent < 0)
        percent = 0;
    if (percent > 100)
        percent = 100;
    bridge->state->progress_percent = percent;
    snprintf(bridge->state->progress_stage, sizeof bridge->state->progress_stage,
             "%s", stage ? stage : "");
    if (bridge->cb)
        bridge->cb(percent, bridge->state->progress_stage, bridge->userdata);
}

static void extract_progress_forward(int percent, const char *stage, void *userdata)
{
    WizardProgressBridge *bridge = (WizardProgressBridge *)userdata;
    if (!bridge)
        return;
    if (percent < 0)
        percent = 0;
    if (percent > 100)
        percent = 100;
    int mapped = bridge->extract_base + (percent * bridge->extract_span) / 100;
    report_progress(bridge, mapped, stage && stage[0] ? stage : "Extracting game assets...");
}

static void remove_stage(const char *stage_dir)
{
    char ignore[128];
    shimmy_fs_remove_tree(stage_dir, ignore, sizeof ignore);
}

static bool fail_install(ShimmyWizardState *state, const char *stage_dir, const char *what, const char *cause)
{
    if (stage_dir && stage_dir[0])
        remove_stage(stage_dir);
    if (snprintf(state->error_message, sizeof state->error_message, "%.150s: %.300s", what,
                 cause && cause[0] ? cause : "unknown error") < 0)
        state->error_message[0] = '\0';
    state->install_running = false;
    state->step = SHIMMY_STEP_COMPLETE;
    return false;
}

static bool group_stage_path(const char *stage_dir, const char *key, char *out, size_t cap)
{
    int n = snprintf(out, cap, "%s/%s", stage_dir, key);
    return n > 0 && (size_t)n < cap;
}

/* Copies src to dst atomically via dst.tmp and rename. */
static bool copy_rom_to_inbox(const char *src, const char *dst, char *err, size_t err_cap)
{
    char tmp[SHIMMY_PATH_MAX];
    int n = snprintf(tmp, sizeof tmp, "%s.tmp", dst);
    if (n <= 0 || (size_t)n >= sizeof tmp) {
        snprintf(err, err_cap, "ROM destination path too long");
        return false;
    }
    if (!shimmy_fs_copy_file(src, tmp, err, err_cap)) {
        shimmy_fs_remove_file(tmp);
        return false;
    }
    if (!shimmy_fs_rename(tmp, dst)) {
        shimmy_fs_remove_file(tmp);
        snprintf(err, err_cap, "failed moving %.180s into place", dst);
        return false;
    }
    return true;
}

static const char *path_leaf_name(const char *path)
{
    const char *name = path ? path : "";
    for (const char *p = name; *p; ++p) {
        if (*p == '/' || *p == '\\')
            name = p + 1;
    }
    return name;
}

static bool same_name(const char *a, const char *b)
{
    while (*a && tolower((unsigned char)*a) == tolower((unsigned char)*b)) {
        ++a;
        ++b;
    }
    return *a == *b;
}

/* Every ROM lands in one folder, so each needs a file name of its own. Case is ignored, as Windows does. */
static bool rom_names_ok(const MediaGroup *groups, size_t group_count, char *err, size_t err_cap)
{
    const char *names[SHIMMY_MAX_MEDIA_ITEMS];
    size_t count = 0;
    for (size_t g = 0; g < group_count; ++g) {
        for (size_t i = 0; i < groups[g].path_count; ++i) {
            const char *leaf = path_leaf_name(groups[g].paths[i]);
            if (!leaf[0] || count == SHIMMY_MAX_MEDIA_ITEMS) {
                snprintf(err, err_cap, "a ROM has no file name or there are too many");
                return false;
            }
            for (size_t k = 0; k < count; ++k) {
                if (same_name(names[k], leaf)) {
                    snprintf(err, err_cap, "two ROMs are named %.120s. Rename one of them", leaf);
                    return false;
                }
            }
            names[count++] = leaf;
        }
    }
    return true;
}

/* Prepares the unified <USER_DIR> tree and copies selected ROMs into <USER_DIR>/roms/
 * with zero heavy asset extraction in the installer. */
static bool install_thin_roms_inbox(const ShimmyWizardState *state,
                                    const MediaGroup *groups,
                                    size_t group_count,
                                    WizardProgressBridge *bridge,
                                    char *err,
                                    size_t err_cap)
{
    const ShimmyGameDescriptor *desc = state->desc;
    if (!rom_names_ok(groups, group_count, err, err_cap))
        return false;
    ShimmyPathEnv env;
    shimmy_paths_env_current(&env);

    char user_dir[SHIMMY_PATH_MAX] = {0};
    if (env.launcher_data && env.launcher_data[0]) {
        if (!shimmy_fs_copy_path(user_dir, sizeof user_dir, env.launcher_data)) {
            snprintf(err, err_cap, "launcher user folder path is too long");
            return false;
        }
        shimmy_fs_strip_seps(user_dir);
    } else if (state->portable_mode) {
        if (!shimmy_fs_join(user_dir, sizeof user_dir, state->install_dir, SHIMMY_PORTABLE_USER_DIR)) {
            snprintf(err, err_cap, "portable user folder path is too long");
            return false;
        }
    } else {
        if (!desc->id || !shimmy_desktop_user_data_dir(desc->id, user_dir, sizeof user_dir)) {
            snprintf(err, err_cap, "cannot resolve standard user data folder");
            return false;
        }
    }

    static const char *const subdirs[] = {
        "roms", "games", "overrides", "mods", "config", "saves", "cache", "logs", "crashes"
    };
    if (!shimmy_desktop_mkdir_p(user_dir, err, err_cap))
        return false;
    for (size_t i = 0; i < sizeof subdirs / sizeof subdirs[0]; ++i) {
        char sub[SHIMMY_PATH_MAX];
        if (!shimmy_fs_join(sub, sizeof sub, user_dir, subdirs[i]) ||
            !shimmy_desktop_mkdir_p(sub, err, err_cap))
            return false;
    }

    char roms_dir[SHIMMY_PATH_MAX];
    if (!shimmy_fs_join(roms_dir, sizeof roms_dir, user_dir, "roms")) {
        snprintf(err, err_cap, "roms inbox path is too long");
        return false;
    }

    size_t total = 0;
    for (size_t g = 0; g < group_count; ++g)
        total += groups[g].path_count;
    size_t copied = 0;
    for (size_t g = 0; g < group_count; ++g) {
        for (size_t i = 0; i < groups[g].path_count; ++i) {
            const char *src = groups[g].paths[i];
            const char *leaf = path_leaf_name(src);
            char dst[SHIMMY_PATH_MAX];
            if (!shimmy_fs_join(dst, sizeof dst, roms_dir, leaf)) {
                snprintf(err, err_cap, "ROM destination path is too long");
                return false;
            }
            int pct = total ? 15 + (int)((copied * 55) / total) : 50;
            report_progress(bridge, pct, "Copying ROM to user inbox...");
            if (!copy_rom_to_inbox(src, dst, err, err_cap))
                return false;
            ++copied;
        }
    }
    report_progress(bridge, 75, "ROMs queued for first launch...");
    return true;
}

/* Extracts every group into stage_dir/<key>. */
static bool extract_groups(ShimmyWizardState *state, const char *stage_dir, MediaGroup *groups, size_t group_count,
                           WizardProgressBridge *bridge, char *err, size_t err_cap)
{
    const ShimmyGameDescriptor *desc = state->desc;
    size_t calls = 0;
    for (size_t g = 0; g < group_count; ++g)
        calls += desc->extract_media_set ? 1 : groups[g].path_count;
    size_t done = 0;
    for (size_t g = 0; g < group_count; ++g) {
        MediaGroup *grp = &groups[g];
        char group_stage[SHIMMY_PATH_MAX];
        if (!group_stage_path(stage_dir, grp->key, group_stage, sizeof group_stage)) {
            snprintf(err, err_cap, "staging path too long for %.64s", grp->key);
            return false;
        }
        if (!shimmy_desktop_mkdir_p(group_stage, err, err_cap))
            return false;
        const char *edition = (has_editions(desc) && strcmp(grp->key, SHIMMY_DEFAULT_PACK_KEY) != 0) ? grp->key : NULL;
        size_t n = desc->extract_media_set ? 1 : grp->path_count;
        for (size_t i = 0; i < n; ++i) {
            bridge->extract_base = 10 + (int)((done * 60) / calls);
            bridge->extract_span = (int)(((done + 1) * 60) / calls) - (int)((done * 60) / calls);
            bool ok;
            if (desc->extract_media_set)
                ok = desc->extract_media_set(grp->paths, grp->path_count, group_stage, extract_progress_forward,
                                             bridge, err, err_cap, desc->userdata);
            else
                ok = desc->extract_media(grp->paths[i], group_stage, edition, extract_progress_forward, bridge,
                                         err, err_cap, desc->userdata);
            if (!ok)
                return false;
            ++done;
        }
    }
    return true;
}

static bool group_marked_keep(const MediaGroup *groups, size_t group_count, const char *key)
{
    for (size_t i = 0; i < group_count; ++i) {
        if (strcmp(groups[i].key, key) == 0)
            return true;
    }
    return false;
}

/* Lists the bucket (a) files that exist under root. */
static void collect_binary_files(const ShimmyWizardState *state, const char **out, char names[][512], size_t *count)
{
    const ShimmyGameDescriptor *desc = state->desc;
    char exe_path[SHIMMY_PATH_MAX];
    size_t n = 0;
    if (shimmy_desktop_clean_binary_path(desc, state->install_dir, exe_path, sizeof exe_path)) {
        size_t base = strlen(state->install_dir);
        const char *rel = exe_path + base;
        while (*rel == '/' || *rel == '\\')
            ++rel;
        snprintf(names[n++], 512, "%s", rel);
    }
    if (desc->id && desc->id[0]) {
        snprintf(names[n++], 512, "%s.png", desc->id);
        snprintf(names[n++], 512, "%s.ico", desc->id);
    }
    snprintf(names[n++], 512, "%s", "version.txt");
    snprintf(names[n++], 512, "%s", SHIMMY_PORTABLE_MARKER);
    size_t kept = 0;
    for (size_t i = 0; i < n; ++i) {
        char full[SHIMMY_PATH_MAX];
        if (shimmy_fs_join(full, sizeof full, state->install_dir, names[i]) && shimmy_fs_exists(full)) {
            if (kept != i)
                memcpy(names[kept], names[i], 512);
            out[kept] = names[kept];
            ++kept;
        }
    }
    *count = kept;
}

bool shimmy_wizard_execute_install(ShimmyWizardState *state,
                                   ShimmyProgressFn on_progress,
                                   void *progress_userdata)
{
    if (!state || !state->desc)
        return false;

    const ShimmyGameDescriptor *desc = state->desc;
    state->step = SHIMMY_STEP_INSTALL;
    state->install_running = true;
    state->install_succeeded = false;
    state->error_message[0] = '\0';
    state->save_notice[0] = '\0';
    state->progress_percent = 0;
    state->progress_stage[0] = '\0';

    WizardProgressBridge bridge = {state, on_progress, progress_userdata, 10, 60};

    shimmy_wizard_refresh_installed(state);
    if ((!state->media_valid && !state->code_only) || !state->install_dir[0]) {
        snprintf(state->error_message, sizeof state->error_message,
                 "Valid media and destination folder are required.");
        state->install_running = false;
        state->step = SHIMMY_STEP_COMPLETE;
        return false;
    }

    char err[256] = {0};
    report_progress(&bridge, 5, "Preparing install directory...");
    if (!shimmy_desktop_mkdir_p(state->install_dir, err, sizeof err))
        return fail_install(state, NULL, "Failed to create install folder", err);

    ShimmyManifest m;
    shimmy_manifest_init(&m);
    shimmy_manifest_load(state->install_dir, &m, err, sizeof err);
    err[0] = '\0';
    const uint32_t schema = shimmy_pack_schema_version(desc);

    MediaGroup groups[SHIMMY_MAX_MEDIA_ITEMS];
    size_t group_count = build_groups(state, groups, SHIMMY_MAX_MEDIA_ITEMS);
    for (size_t i = 0; i < group_count; ++i) {
        if (!shimmy_manifest_key_valid(groups[i].key)) {
            shimmy_manifest_free(&m);
            return fail_install(state, NULL, "Unsupported edition key", groups[i].key);
        }
    }
    const char *keys[SHIMMY_MAX_MEDIA_ITEMS];
    for (size_t i = 0; i < group_count; ++i)
        keys[i] = groups[i].key;
    state->applied_lifecycle = shimmy_manifest_classify(&m, keys, group_count, schema);
    const bool was_portable = shimmy_paths_detect_mode(state->install_dir) == SHIMMY_INSTALL_PORTABLE;

    /* Build unique staging folder inside install_dir so moves/copies stay on the same filesystem. */
    char stage_dir[SHIMMY_PATH_MAX];
#if defined(_WIN32)
    unsigned long pid = (unsigned long)GetCurrentProcessId();
#else
    unsigned long pid = (unsigned long)getpid();
#endif
    int sn = snprintf(stage_dir, sizeof stage_dir, "%s/.shimmy-stage-%lu", state->install_dir, pid);
    if (sn <= 0 || (size_t)sn >= sizeof stage_dir) {
        shimmy_manifest_free(&m);
        return fail_install(state, NULL, "Failed to create staging folder", "path too long");
    }
    remove_stage(stage_dir);
    if (!shimmy_desktop_mkdir_p(stage_dir, err, sizeof err)) {
        shimmy_manifest_free(&m);
        return fail_install(state, NULL, "Failed to create staging folder", err);
    }

    const bool can_extract = !desc->roms_inbox && (desc->extract_media_set || desc->extract_media);
    if (desc->roms_inbox) {
        if (!install_thin_roms_inbox(state, groups, group_count, &bridge, err, sizeof err)) {
            shimmy_manifest_free(&m);
            return fail_install(state, stage_dir, "ROM inbox setup failed", err);
        }
    } else if (can_extract && group_count > 0) {
        report_progress(&bridge, 10, "Extracting game assets...");
        for (size_t i = 0; i < group_count; ++i) {
            if (!group_hash(&groups[i])) {
                shimmy_manifest_free(&m);
                return fail_install(state, stage_dir, "Cannot read the game media", groups[i].paths[0]);
            }
        }
        if (!extract_groups(state, stage_dir, groups, group_count, &bridge, err, sizeof err)) {
            shimmy_manifest_free(&m);
            return fail_install(state, stage_dir, "Asset extraction failed", err);
        }

        report_progress(&bridge, 75, "Applying files while preserving user data...");
        for (size_t i = 0; i < group_count; ++i) {
            char group_stage[SHIMMY_PATH_MAX];
            if (!group_stage_path(stage_dir, groups[i].key, group_stage, sizeof group_stage)) {
                shimmy_manifest_free(&m);
                return fail_install(state, stage_dir, "Failed to copy extracted files", "staging path too long");
            }
            if (!shimmy_manifest_install_pack(state->install_dir, &m, group_stage, groups[i].key, groups[i].sha,
                                              schema, err, sizeof err)) {
                shimmy_manifest_free(&m);
                return fail_install(state, stage_dir, "Failed to copy extracted files", err);
            }
        }
    }
    remove_stage(stage_dir);

    /* Editions the player removed, and with Clean Reinstall every pack that was not supplied again. */
    const bool clean = state->clean_reinstall && group_count > 0;
    for (size_t i = 0; i < state->edition_count; ++i) {
        const ShimmyInstalledEdition *e = &state->editions[i];
        bool drop = e->installed && !group_marked_keep(groups, group_count, e->key) &&
                    (e->remove_requested || clean);
        if (drop && !shimmy_manifest_remove_pack(state->install_dir, &m, e->key, err, sizeof err)) {
            shimmy_manifest_free(&m);
            return fail_install(state, NULL, "Failed to remove an edition", err);
        }
    }

    report_progress(&bridge, 82, "Installing standalone game binary...");
    if (desc->install_binary && !state->in_place) {
        if (!desc->install_binary(desc, state->install_dir, NULL, err, sizeof err, desc->userdata)) {
            shimmy_manifest_free(&m);
            return fail_install(state, NULL, "Failed to install game binary", err);
        }
    }

    /* On an in place first run the running binary is already the game. */
    if (!(state->in_place &&
          shimmy_paths_binary_path(state->installed_binary_path, sizeof state->installed_binary_path)) &&
        !shimmy_desktop_clean_binary_path(desc, state->install_dir, state->installed_binary_path,
                                          sizeof state->installed_binary_path)) {
        shimmy_manifest_free(&m);
        return fail_install(state, NULL, "Failed to name the game binary", "path too long or no executable name");
    }

    /* Save the embedded game_icon_png as <id>.png for the uninstaller
     * sidebar and the Linux .desktop. A Windows .lnk needs an .ico (Explorer shows a blank page
     * for a PNG), so Windows writes <id>.ico beside it and the shortcut points at the .ico. */
#if defined(_WIN32)
    const bool icon_as_ico = true;
#else
    const bool icon_as_ico = false;
#endif
    if (!state->in_place && desc->game_icon_png && desc->game_icon_png_size > 0 &&
        !shimmy_desktop_save_install_icons(state->install_dir, desc->id, desc->game_icon_png, desc->game_icon_png_size,
                                           icon_as_ico, state->installed_icon_path, sizeof state->installed_icon_path,
                                           err, sizeof err)) {
        shimmy_manifest_free(&m);
        return fail_install(state, NULL, "Failed to save the game icon", err);
    }

    report_progress(&bridge, 90, "Writing version marker...");
    if (desc->version && desc->version[0]) {
        if (!shimmy_write_version_file(state->install_dir, NULL, desc->version, err, sizeof err)) {
            shimmy_manifest_free(&m);
            return fail_install(state, NULL, "Failed to write version.txt", err);
        }
    }

    char std_user[SHIMMY_PATH_MAX] = {0};
    if (desc->id)
        shimmy_desktop_user_data_dir(desc->id, std_user, sizeof std_user);
    if (state->portable_mode) {
        report_progress(&bridge, 95, "Writing portable marker...");
        if (!shimmy_paths_write_portable_marker(state->install_dir, err, sizeof err)) {
            shimmy_manifest_free(&m);
            return fail_install(state, NULL, "Failed to write portable.txt", err);
        }
        if (!state->in_place &&
            snprintf(state->save_notice, sizeof state->save_notice,
                     was_portable ? "Portable mode stays on. Saves are kept in %.500s/user."
                                  : "Portable mode is on. Saves are kept in %.500s/user.",
                     state->install_dir) < 0)
            state->save_notice[0] = '\0';
    } else {
        if (!state->in_place) {
            char marker[SHIMMY_PATH_MAX];
            /* A marker that stays would keep the game in Portable mode against the player's choice. */
            if (!shimmy_fs_join(marker, sizeof marker, state->install_dir, SHIMMY_PORTABLE_MARKER) ||
                !shimmy_fs_remove_file(marker)) {
                shimmy_manifest_free(&m);
                return fail_install(state, NULL, "Failed to leave Portable mode", "cannot remove portable.txt");
            }
            int notice_n;
            if (was_portable)
                notice_n = snprintf(state->save_notice, sizeof state->save_notice,
                                    "Portable mode is off. Saves now go to %.250s. Saves from portable play stay in "
                                    "%.250s/user and are not moved.",
                                    std_user[0] ? std_user : "the per user data folder", state->install_dir);
            else
                notice_n = snprintf(state->save_notice, sizeof state->save_notice, "Saves are kept in %.500s.",
                                    std_user[0] ? std_user : "the per user data folder");
            if (notice_n < 0)
                state->save_notice[0] = '\0';
        }
        if (state->create_desktop_shortcut || state->create_menu_shortcut) {
            report_progress(&bridge, 95, "Registering shortcuts...");
            bool shortcuts_ok = true;
            if (desc->register_shortcuts) {
                shortcuts_ok = desc->register_shortcuts(desc,
                                                        state->install_dir,
                                                        state->installed_binary_path,
                                                        state->installed_icon_path,
                                                        state->create_desktop_shortcut,
                                                        state->create_menu_shortcut,
                                                        err,
                                                        sizeof err,
                                                        desc->userdata);
            } else {
                shortcuts_ok = shimmy_desktop_register_shortcuts(desc,
                                                                 state->install_dir,
                                                                 state->installed_binary_path,
                                                                 state->installed_icon_path,
                                                                 state->create_desktop_shortcut,
                                                                 state->create_menu_shortcut,
                                                                 err,
                                                                 sizeof err);
            }
            if (!shortcuts_ok) {
                shimmy_manifest_free(&m);
                return fail_install(state, NULL, "Failed to register shortcuts", err);
            }
        }
    }

    /* The manifest is written last: bucket (a) names what exists now and the packs are already in. */
    const char *binary_ptrs[8];
    char binary_names[8][512];
    size_t binary_count = 0;
    collect_binary_files(state, binary_ptrs, binary_names, &binary_count);
    snprintf(m.game_id, sizeof m.game_id, "%s", desc->id ? desc->id : "");
    snprintf(m.version, sizeof m.version, "%s", desc->version ? desc->version : "");
    m.portable = state->portable_mode;
    if (!shimmy_manifest_set_binary_files(&m, binary_ptrs, binary_count) ||
        !shimmy_manifest_save(state->install_dir, &m, err, sizeof err)) {
        shimmy_manifest_free(&m);
        return fail_install(state, NULL, "Failed to write install-manifest.json", err);
    }
    shimmy_manifest_free(&m);
    for (size_t i = 0; i < state->edition_count; ++i)
        state->editions[i].remove_requested = false;
    state->clean_reinstall = false;

    report_progress(&bridge, 100, "Installation complete.");
    state->install_running = false;
    state->install_succeeded = true;
    shimmy_wizard_refresh_version(state);
    state->step = SHIMMY_STEP_COMPLETE;
    return true;
}
