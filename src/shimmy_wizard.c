/* SPDX-License-Identifier: MIT */
#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "shimmy/wizard.h"
#include "shimmy/desktop.h"
#include "shimmy/paths.h"
#include "shimmy/uninstall.h"
#include "shimmy_wizard_internal.h"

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

void shimmy_wizard_init(ShimmyWizardState *state, const ShimmyGameDescriptor *desc)
{
    if (!state)
        return;
    memset(state, 0, sizeof *state);
    state->desc = desc;
    state->step = SHIMMY_STEP_SELECT_MEDIA;
    state->create_desktop_shortcut = true;
    state->create_menu_shortcut = true;
    state->launch_on_finish = true;

    if (desc && desc->id)
        shimmy_desktop_default_install_dir(desc->id, state->install_dir, sizeof state->install_dir);

    shimmy_wizard_refresh_version(state);
}

void shimmy_wizard_destroy(ShimmyWizardState *state)
{
    if (!state)
        return;
    free(state->extracted_icon_rgba);
    state->extracted_icon_rgba = NULL;
    state->extracted_icon_w = 0;
    state->extracted_icon_h = 0;
}

const char *shimmy_wizard_step_title(ShimmyWizardStep step)
{
    switch (step) {
    case SHIMMY_STEP_SELECT_MEDIA:
        return "Select Media";
    case SHIMMY_STEP_DESTINATION:
        return "Destination and Options";
    case SHIMMY_STEP_READY:
        return "Ready to Install";
    case SHIMMY_STEP_INSTALLING:
        return "Installing";
    case SHIMMY_STEP_FINISH:
        return "Finish";
    default:
        return "";
    }
}

const char *shimmy_wizard_step_subtitle(ShimmyWizardStep step)
{
    switch (step) {
    case SHIMMY_STEP_SELECT_MEDIA:
        return "Choose your original game media to extract assets.";
    case SHIMMY_STEP_DESTINATION:
        return "Choose an install folder and installation options.";
    case SHIMMY_STEP_READY:
        return "Review your settings before installation begins.";
    case SHIMMY_STEP_INSTALLING:
        return "Extracting assets and setting up the game binary.";
    case SHIMMY_STEP_FINISH:
        return "Setup summary and launch options.";
    default:
        return "";
    }
}

void shimmy_wizard_refresh_version(ShimmyWizardState *state)
{
    if (!state || !state->desc)
        return;
    state->installed_version[0] = '\0';
    if (state->install_dir[0]) {
        shimmy_detect_installed_version(state->desc,
                                        state->install_dir,
                                        state->edition_key[0] ? state->edition_key : NULL,
                                        state->installed_version,
                                        sizeof state->installed_version);
    }
    state->version_summary = shimmy_compare_versions(
        state->installed_version[0] ? state->installed_version : NULL,
        state->desc->version);
}

bool shimmy_wizard_set_media(ShimmyWizardState *state, const char *media_path)
{
    if (!state || !state->desc)
        return false;

    state->media_valid = false;
    state->edition_key[0] = '\0';
    state->edition_label[0] = '\0';
    state->media_status[0] = '\0';
    free(state->extracted_icon_rgba);
    state->extracted_icon_rgba = NULL;
    state->extracted_icon_w = 0;
    state->extracted_icon_h = 0;

    if (!media_path || !media_path[0]) {
        state->media_path[0] = '\0';
        snprintf(state->media_status, sizeof state->media_status, "No media selected.");
        shimmy_wizard_refresh_version(state);
        return false;
    }

    snprintf(state->media_path, sizeof state->media_path, "%s", media_path);

    if (state->desc->validate_media) {
        char err[256] = {0};
        bool ok = state->desc->validate_media(media_path,
                                              state->edition_key,
                                              sizeof state->edition_key,
                                              state->edition_label,
                                              sizeof state->edition_label,
                                              err,
                                              sizeof err,
                                              state->desc->userdata);
        if (!ok) {
            snprintf(state->media_status, sizeof state->media_status, "%s",
                     err[0] ? err : "Selected media could not be validated.");
            shimmy_wizard_refresh_version(state);
            return false;
        }
        if (state->edition_key[0] && !state->edition_label[0]) {
            const ShimmyEdition *ed = shimmy_find_edition(state->desc, state->edition_key);
            if (ed && ed->label)
                snprintf(state->edition_label, sizeof state->edition_label, "%s", ed->label);
        }
    }

    state->media_valid = true;
    if (state->edition_label[0]) {
        snprintf(state->media_status, sizeof state->media_status, "Verified: %s", state->edition_label);
    } else {
        snprintf(state->media_status, sizeof state->media_status, "Media verified.");
    }

    if (state->desc->extract_icon) {
        uint8_t *rgba = NULL;
        int w = 0;
        int h = 0;
        if (state->desc->extract_icon(media_path, &rgba, &w, &h, state->desc->userdata) &&
            rgba && w > 0 && h > 0) {
            state->extracted_icon_rgba = rgba;
            state->extracted_icon_w = w;
            state->extracted_icon_h = h;
        } else {
            free(rgba);
        }
    }

    shimmy_wizard_refresh_version(state);
    return true;
}

static void drop_extracted_icon(ShimmyWizardState *state)
{
    free(state->extracted_icon_rgba);
    state->extracted_icon_rgba = NULL;
    state->extracted_icon_w = 0;
    state->extracted_icon_h = 0;
}

/* Lexical form used to compare two media paths: forward slashes, no empty, "." or ".." segments,
 * no trailing slash, and lowercase on Windows where paths ignore case. */
static void normalize_media_path(const char *in, char *out, size_t cap)
{
    if (!out || cap == 0)
        return;
    out[0] = '\0';
    if (!in)
        return;
    size_t seg_start[SHIMMY_PATH_MAX / 2];
    bool seg_up[SHIMMY_PATH_MAX / 2];
    size_t depth = 0;
    size_t n = 0;
    bool absolute = (in[0] == '/' || in[0] == '\\');
    if (absolute && cap > 1)
        out[n++] = '/';
    const char *p = in;
    while (*p) {
        while (*p == '/' || *p == '\\')
            p++;
        const char *s = p;
        while (*p && *p != '/' && *p != '\\')
            p++;
        size_t len = (size_t)(p - s);
        if (len == 0 || (len == 1 && s[0] == '.'))
            continue;
        bool up = (len == 2 && s[0] == '.' && s[1] == '.');
        if (up && depth > 0 && !seg_up[depth - 1]) {
            n = seg_start[--depth];
            continue;
        }
        size_t start = n;
        if (depth > 0 || (!absolute && start > 0)) {
            if (n + 1 >= cap)
                break;
            out[n++] = '/';
        }
        if (n + len >= cap)
            break;
        memcpy(out + n, s, len);
        n += len;
        if (depth < sizeof seg_start / sizeof seg_start[0]) {
            seg_up[depth] = up;
            seg_start[depth++] = start;
        }
    }
    out[n] = '\0';
#if defined(_WIN32)
    for (size_t i = 0; i < n; ++i)
        if (out[i] >= 'A' && out[i] <= 'Z')
            out[i] = (char)(out[i] - 'A' + 'a');
#endif
}

static bool media_is_duplicate(const ShimmyWizardState *state, const ShimmyMediaItem *item)
{
    char want[SHIMMY_PATH_MAX];
    char have[SHIMMY_PATH_MAX];
    normalize_media_path(item->path, want, sizeof want);
    for (size_t i = 0; i < state->media_count; ++i) {
        const ShimmyMediaItem *it = &state->media_items[i];
        if (item->edition_key[0] && strcmp(it->edition_key, item->edition_key) == 0)
            return true;
        normalize_media_path(it->path, have, sizeof have);
        if (strcmp(have, want) == 0)
            return true;
    }
    return false;
}

static void media_list_status(ShimmyWizardState *state)
{
    state->media_valid = state->media_count > 0;
    state->media_error = false;
    if (state->media_count == 0) {
        state->media_path[0] = '\0';
        snprintf(state->media_status, sizeof state->media_status, "No media selected.");
        return;
    }
    snprintf(state->media_path, sizeof state->media_path, "%s",
             state->media_items[state->media_count - 1].path);
    snprintf(state->media_status, sizeof state->media_status, "%zu media item%s verified.",
             state->media_count, state->media_count == 1 ? "" : "s");
}

static void media_refused(ShimmyWizardState *state, const char *cause)
{
    state->media_error = true;
    snprintf(state->media_status, sizeof state->media_status, "%s", cause);
}

bool shimmy_wizard_add_media(ShimmyWizardState *state, const char *media_path)
{
    if (!state || !state->desc)
        return false;
    if (!media_path || !media_path[0]) {
        media_refused(state, "No media selected.");
        return false;
    }
    if (state->media_count >= SHIMMY_MAX_MEDIA_ITEMS) {
        media_refused(state, "The media list is full.");
        return false;
    }

    ShimmyMediaItem item;
    memset(&item, 0, sizeof item);
    int pn = snprintf(item.path, sizeof item.path, "%s", media_path);
    if (pn <= 0 || (size_t)pn >= sizeof item.path) {
        media_refused(state, "The media path is too long.");
        return false;
    }
    if (state->desc->validate_media) {
        char err[256] = {0};
        if (!state->desc->validate_media(media_path,
                                         item.edition_key,
                                         sizeof item.edition_key,
                                         item.edition_label,
                                         sizeof item.edition_label,
                                         err,
                                         sizeof err,
                                         state->desc->userdata)) {
            media_refused(state, err[0] ? err : "Selected media could not be validated.");
            return false;
        }
        if (item.edition_key[0] && !item.edition_label[0]) {
            const ShimmyEdition *ed = shimmy_find_edition(state->desc, item.edition_key);
            if (ed && ed->label)
                snprintf(item.edition_label, sizeof item.edition_label, "%s", ed->label);
        }
    }
    if (media_is_duplicate(state, &item)) {
        media_refused(state, "That media is already in the list.");
        return false;
    }

    state->media_items[state->media_count++] = item;
    if (state->media_count == 1 && state->desc->extract_icon) {
        uint8_t *rgba = NULL;
        int w = 0;
        int h = 0;
        drop_extracted_icon(state);
        if (state->desc->extract_icon(media_path, &rgba, &w, &h, state->desc->userdata) &&
            rgba && w > 0 && h > 0) {
            state->extracted_icon_rgba = rgba;
            state->extracted_icon_w = w;
            state->extracted_icon_h = h;
        } else {
            free(rgba);
        }
    }
    media_list_status(state);
    shimmy_wizard_refresh_version(state);
    return true;
}

bool shimmy_wizard_remove_media(ShimmyWizardState *state, size_t index)
{
    if (!state || index >= state->media_count)
        return false;
    memmove(&state->media_items[index], &state->media_items[index + 1],
            (state->media_count - index - 1) * sizeof state->media_items[0]);
    state->media_count--;
    memset(&state->media_items[state->media_count], 0, sizeof state->media_items[0]);
    if (state->media_count == 0)
        drop_extracted_icon(state);
    media_list_status(state);
    shimmy_wizard_refresh_version(state);
    return true;
}

void shimmy_wizard_clear_media(ShimmyWizardState *state)
{
    if (!state)
        return;
    memset(state->media_items, 0, sizeof state->media_items);
    state->media_count = 0;
    state->edition_key[0] = '\0';
    state->edition_label[0] = '\0';
    drop_extracted_icon(state);
    media_list_status(state);
    shimmy_wizard_refresh_version(state);
}

bool shimmy_wizard_choose_media(ShimmyWizardState *state, const char *media_path)
{
    if (!state || !state->desc)
        return false;
    if (state->desc->multi_media)
        return shimmy_wizard_add_media(state, media_path);
    return shimmy_wizard_set_media(state, media_path);
}

void shimmy_wizard_media_row_text(const ShimmyMediaItem *item, char *out, size_t out_cap)
{
    if (!out || out_cap == 0)
        return;
    out[0] = '\0';
    if (!item)
        return;
    const char *name = item->path;
    for (const char *p = item->path; *p; ++p)
        if (*p == '/' || *p == '\\')
            name = p + 1;
    if (item->edition_label[0])
        snprintf(out, out_cap, "%s: %s", item->edition_label, name);
    else
        snprintf(out, out_cap, "%s", name);
}

void shimmy_wizard_set_destination(ShimmyWizardState *state, const char *install_dir)
{
    if (!state)
        return;
    if (install_dir && install_dir[0])
        snprintf(state->install_dir, sizeof state->install_dir, "%s", install_dir);
    else
        state->install_dir[0] = '\0';
    shimmy_wizard_refresh_version(state);
}

bool shimmy_wizard_can_go_back(const ShimmyWizardState *state)
{
    if (!state)
        return false;
    return state->step == SHIMMY_STEP_DESTINATION || state->step == SHIMMY_STEP_READY;
}

bool shimmy_wizard_can_go_next(const ShimmyWizardState *state)
{
    if (!state)
        return false;
    switch (state->step) {
    case SHIMMY_STEP_SELECT_MEDIA:
        return state->media_valid;
    case SHIMMY_STEP_DESTINATION:
        return state->install_dir[0] != '\0';
    case SHIMMY_STEP_READY:
        return state->media_valid && state->install_dir[0] != '\0';
    case SHIMMY_STEP_INSTALLING:
        return false;
    case SHIMMY_STEP_FINISH:
        return true;
    default:
        return false;
    }
}

bool shimmy_wizard_go_back(ShimmyWizardState *state)
{
    if (!shimmy_wizard_can_go_back(state))
        return false;
    state->step = (ShimmyWizardStep)((int)state->step - 1);
    return true;
}

bool shimmy_wizard_go_next(ShimmyWizardState *state)
{
    if (!shimmy_wizard_can_go_next(state))
        return false;
    if (state->step < SHIMMY_STEP_FINISH) {
        state->step = (ShimmyWizardStep)((int)state->step + 1);
        if (state->step == SHIMMY_STEP_DESTINATION || state->step == SHIMMY_STEP_READY)
            shimmy_wizard_refresh_version(state);
    }
    return true;
}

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
    /* Map extractor 0..100 into its share of overall 10..70. */
    if (percent < 0)
        percent = 0;
    if (percent > 100)
        percent = 100;
    int mapped = bridge->extract_base + (percent * bridge->extract_span) / 100;
    report_progress(bridge, mapped, stage && stage[0] ? stage : "Extracting game assets...");
}

/* Extracts the selected media into stage_dir. extract_media_set takes the whole set in one call.
 * Otherwise a multi-media list calls extract_media once per item, staging an edition item of an
 * edition table into stage_dir/<edition_key>, and a single selection calls it once as before. */
static bool extract_assets(ShimmyWizardState *state,
                           const char *stage_dir,
                           const char *effective_edition,
                           WizardProgressBridge *bridge,
                           char *err,
                           size_t err_cap)
{
    const ShimmyGameDescriptor *desc = state->desc;
    const char *paths[SHIMMY_MAX_MEDIA_ITEMS];
    size_t count = 0;
    if (desc->multi_media) {
        for (; count < state->media_count && count < SHIMMY_MAX_MEDIA_ITEMS; ++count)
            paths[count] = state->media_items[count].path;
    } else {
        paths[count++] = state->media_path;
    }

    if (desc->extract_media_set)
        return desc->extract_media_set(paths, count, stage_dir, extract_progress_forward, bridge,
                                       err, err_cap, desc->userdata);

    if (!desc->multi_media)
        return desc->extract_media(state->media_path, stage_dir, effective_edition,
                                   extract_progress_forward, bridge, err, err_cap, desc->userdata);

    bool has_editions = desc->editions && desc->edition_count > 0;
    for (size_t i = 0; i < count; ++i) {
        const ShimmyMediaItem *item = &state->media_items[i];
        const char *edition = (has_editions && item->edition_key[0]) ? item->edition_key : NULL;
        char item_stage[SHIMMY_PATH_MAX];
        int n = edition ? snprintf(item_stage, sizeof item_stage, "%s/%s", stage_dir, edition)
                        : snprintf(item_stage, sizeof item_stage, "%s", stage_dir);
        if (n <= 0 || (size_t)n >= sizeof item_stage) {
            snprintf(err, err_cap, "staging path too long for %s", item->path);
            return false;
        }
        if (edition && !shimmy_desktop_mkdir_p(item_stage, err, err_cap))
            return false;
        bridge->extract_base = 10 + (int)((i * 60) / count);
        bridge->extract_span = (int)(((i + 1) * 60) / count) - (int)((i * 60) / count);
        if (!desc->extract_media(item->path, item_stage, edition, extract_progress_forward, bridge,
                                 err, err_cap, desc->userdata))
            return false;
    }
    return true;
}

bool shimmy_wizard_execute_install(ShimmyWizardState *state,
                                   ShimmyProgressFn on_progress,
                                   void *progress_userdata)
{
    if (!state || !state->desc)
        return false;

    const ShimmyGameDescriptor *desc = state->desc;
    state->step = SHIMMY_STEP_INSTALLING;
    state->install_running = true;
    state->install_succeeded = false;
    state->error_message[0] = '\0';
    state->progress_percent = 0;
    state->progress_stage[0] = '\0';

    WizardProgressBridge bridge = {state, on_progress, progress_userdata, 10, 60};

    if (!state->media_valid || !state->install_dir[0]) {
        snprintf(state->error_message, sizeof state->error_message,
                 "Valid media and destination folder are required.");
        state->install_running = false;
        state->step = SHIMMY_STEP_FINISH;
        return false;
    }

    char err[256] = {0};
    report_progress(&bridge, 5, "Preparing install directory...");
    if (!shimmy_desktop_mkdir_p(state->install_dir, err, sizeof err)) {
        snprintf(state->error_message, sizeof state->error_message,
                 "Failed to create install folder: %s", err);
        state->install_running = false;
        state->step = SHIMMY_STEP_FINISH;
        return false;
    }

    /* Build unique staging folder inside install_dir so moves/copies stay on the same filesystem. */
    char stage_dir[SHIMMY_PATH_MAX];
#if defined(_WIN32)
    unsigned long pid = (unsigned long)GetCurrentProcessId();
#else
    unsigned long pid = (unsigned long)getpid();
#endif
    int sn = snprintf(stage_dir, sizeof stage_dir, "%s/.shimmy-stage-%lu", state->install_dir, pid);
    if (sn <= 0 || (size_t)sn >= sizeof stage_dir ||
        !shimmy_desktop_mkdir_p(stage_dir, err, sizeof err)) {
        snprintf(state->error_message, sizeof state->error_message,
                 "Failed to create staging folder: %s", err[0] ? err : "path too long");
        state->install_running = false;
        state->step = SHIMMY_STEP_FINISH;
        return false;
    }

    /* A multi-media install is single-root, so only a single-media install has an edition. */
    const char *effective_edition =
        (!desc->multi_media && desc->editions && desc->edition_count > 0 && state->edition_key[0])
            ? state->edition_key
            : NULL;

    char asset_target[SHIMMY_PATH_MAX];
    if (effective_edition) {
        int an = snprintf(asset_target, sizeof asset_target, "%s/%s", state->install_dir, effective_edition);
        if (an <= 0 || (size_t)an >= sizeof asset_target) {
            shimmy_desktop_uninstall(stage_dir, NULL, 0, true, NULL, 0);
            snprintf(state->error_message, sizeof state->error_message, "Edition destination path too long.");
            state->install_running = false;
            state->step = SHIMMY_STEP_FINISH;
            return false;
        }
    } else {
        snprintf(asset_target, sizeof asset_target, "%s", state->install_dir);
    }

    if (desc->extract_media_set || desc->extract_media) {
        report_progress(&bridge, 10, "Extracting game assets...");
        if (!extract_assets(state, stage_dir, effective_edition, &bridge, err, sizeof err)) {
            shimmy_desktop_uninstall(stage_dir, NULL, 0, true, NULL, 0);
            snprintf(state->error_message, sizeof state->error_message,
                     "Asset extraction failed: %s", err[0] ? err : "unknown error");
            state->install_running = false;
            state->step = SHIMMY_STEP_FINISH;
            return false;
        }
    }

    report_progress(&bridge, 75, "Applying files while preserving user data...");
    if (!shimmy_desktop_install_staged(stage_dir,
                                       asset_target,
                                       desc->preserved_user_paths,
                                       desc->preserved_user_path_count,
                                       err,
                                       sizeof err)) {
        shimmy_desktop_uninstall(stage_dir, NULL, 0, true, NULL, 0);
        snprintf(state->error_message, sizeof state->error_message,
                 "Failed to copy extracted files: %s", err[0] ? err : "unknown error");
        state->install_running = false;
        state->step = SHIMMY_STEP_FINISH;
        return false;
    }

    shimmy_desktop_uninstall(stage_dir, NULL, 0, true, NULL, 0);

    report_progress(&bridge, 82, "Installing standalone game binary...");
    if (desc->install_binary) {
        if (!desc->install_binary(desc, state->install_dir, effective_edition,
                                  err, sizeof err, desc->userdata)) {
            snprintf(state->error_message, sizeof state->error_message,
                     "Failed to install game binary: %s", err[0] ? err : "unknown error");
            state->install_running = false;
            state->step = SHIMMY_STEP_FINISH;
            return false;
        }
    }

    shimmy_desktop_clean_binary_path(desc, state->install_dir,
                                     state->installed_binary_path,
                                     sizeof state->installed_binary_path);

    /* Save extracted game icon (or embedded game_icon_png) for shortcuts. */
    state->installed_icon_path[0] = '\0';
    if (state->extracted_icon_rgba && state->extracted_icon_w > 0 && state->extracted_icon_h > 0) {
        char icon_out[SHIMMY_PATH_MAX];
        int in = snprintf(icon_out, sizeof icon_out, "%s/%s.png", state->install_dir, desc->id ? desc->id : "icon");
        if (in > 0 && (size_t)in < sizeof icon_out &&
            shimmy_write_rgba_png(icon_out, state->extracted_icon_rgba,
                                  state->extracted_icon_w, state->extracted_icon_h, NULL, 0)) {
            snprintf(state->installed_icon_path, sizeof state->installed_icon_path, "%s", icon_out);
        }
    } else if (desc->game_icon_png && desc->game_icon_png_size >= 8) {
        char icon_out[SHIMMY_PATH_MAX];
        int in = snprintf(icon_out, sizeof icon_out, "%s/%s.png", state->install_dir, desc->id ? desc->id : "icon");
        FILE *f = (in > 0 && (size_t)in < sizeof icon_out) ? fopen(icon_out, "wb") : NULL;
        if (f) {
            if (fwrite(desc->game_icon_png, 1, desc->game_icon_png_size, f) == desc->game_icon_png_size)
                snprintf(state->installed_icon_path, sizeof state->installed_icon_path, "%s", icon_out);
            fclose(f);
        }
    }

    report_progress(&bridge, 90, "Writing version marker...");
    if (desc->version && desc->version[0]) {
        if (!shimmy_write_version_file(state->install_dir, effective_edition, desc->version,
                                       err, sizeof err)) {
            snprintf(state->error_message, sizeof state->error_message,
                     "Failed to write version.txt: %s", err[0] ? err : "unknown error");
            state->install_running = false;
            state->step = SHIMMY_STEP_FINISH;
            return false;
        }
    }

    if (state->portable_mode) {
        report_progress(&bridge, 95, "Writing portable marker...");
        if (!shimmy_paths_write_portable_marker(state->install_dir, err, sizeof err)) {
            snprintf(state->error_message, sizeof state->error_message,
                     "Failed to write portable.txt: %s", err[0] ? err : "unknown error");
            state->install_running = false;
            state->step = SHIMMY_STEP_FINISH;
            return false;
        }
    } else if (state->create_desktop_shortcut || state->create_menu_shortcut) {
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
            snprintf(state->error_message, sizeof state->error_message,
                     "Failed to register shortcuts: %s", err[0] ? err : "unknown error");
            state->install_running = false;
            state->step = SHIMMY_STEP_FINISH;
            return false;
        }
    }

    report_progress(&bridge, 100, "Installation complete.");
    state->install_running = false;
    state->install_succeeded = true;
    shimmy_wizard_refresh_version(state);
    state->step = SHIMMY_STEP_FINISH;
    return true;
}

const char *shimmy_wizard_support_link(const ShimmyWizardState *state)
{
    if (!state || state->step != SHIMMY_STEP_FINISH || !state->install_succeeded)
        return NULL;
    return shimmy_support_url(state->desc);
}

bool shimmy_wizard_open_support_link(const ShimmyWizardState *state, ShimmyOpenUrlFn open_url, void *ctx)
{
    const char *url = shimmy_wizard_support_link(state);
    if (!url || !open_url)
        return false;
    return open_url(url, ctx);
}

#if defined(SHIMMY_HAS_GUI)
static int default_run_gui(const ShimmyGameDescriptor *desc)
{
    return shimmy_run_gui(desc);
}
#else
static int default_run_gui(const ShimmyGameDescriptor *desc)
{
    (void)desc;
    fprintf(stderr, "installer: this build has no desktop GUI. Rebuild Shimmy with SHIMMY_BUILD_GUI=ON.\n");
    return 1;
}
#endif

static ShimmyRunGuiFn g_run_gui = NULL;

void shimmy_installer_set_gui_runner(ShimmyRunGuiFn run_gui)
{
    g_run_gui = run_gui;
}

static bool is_uninstall_flag(const char *a)
{
    return a && (strcmp(a, "--uninstall") == 0 || strcmp(a, "--keep-user-data") == 0 ||
                 strcmp(a, "--remove-everything") == 0 || strcmp(a, "--silent") == 0);
}

int shimmy_installer_main(const ShimmyGameDescriptor *desc, int argc, char **argv)
{
    if (!desc) {
        fprintf(stderr, "installer: missing game descriptor\n");
        return 2;
    }
    bool uninstall = false;
    bool explicit_uninstall = false;
    for (int i = 1; i < argc && argv; ++i) {
        if (!argv[i])
            continue;
        if (strcmp(argv[i], "--version") == 0) {
            printf("%s installer %s\n", shimmy_display_title(desc), desc->version ? desc->version : "");
            return 0;
        }
        if (strcmp(argv[i], "--uninstall") == 0)
            explicit_uninstall = true;
        if (is_uninstall_flag(argv[i]))
            uninstall = true;
    }
    if (!uninstall)
        return (g_run_gui ? g_run_gui : default_run_gui)(desc);
    if (explicit_uninstall)
        return shimmy_uninstall_main(desc, argc, argv);

    /* A silent or choice flag alone still means uninstall, so --uninstall is implied. */
    char **with_flag = (char **)calloc((size_t)argc + 2u, sizeof *with_flag);
    if (!with_flag) {
        fprintf(stderr, "installer: out of memory\n");
        return 1;
    }
    char flag[] = "--uninstall";
    with_flag[0] = (argc > 0 && argv[0]) ? argv[0] : flag;
    with_flag[1] = flag;
    for (int i = 1; i < argc; ++i)
        with_flag[i + 1] = argv[i];
    int rc = shimmy_uninstall_main(desc, argc + 1, with_flag);
    free(with_flag);
    return rc;
}

bool shimmy_wizard_launch_installed_game(ShimmyWizardState *state)
{
    if (!state || !state->desc || !state->install_succeeded || !state->installed_binary_path[0])
        return false;
    char err[256] = {0};
    if (state->desc->launch_game) {
        if (!state->desc->launch_game(state->desc,
                                      state->install_dir,
                                      state->installed_binary_path,
                                      err,
                                      sizeof err,
                                      state->desc->userdata)) {
            snprintf(state->error_message, sizeof state->error_message, "%s",
                     err[0] ? err : "Failed to launch game.");
            return false;
        }
        return true;
    }
    if (!shimmy_desktop_launch_binary(state->installed_binary_path, state->install_dir,
                                      err, sizeof err)) {
        snprintf(state->error_message, sizeof state->error_message, "%s",
                 err[0] ? err : "Failed to launch game.");
        return false;
    }
    return true;
}
