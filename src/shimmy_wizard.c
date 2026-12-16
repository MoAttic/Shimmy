/* SPDX-License-Identifier: MIT */
#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "shimmy/wizard.h"
#include "shimmy/desktop.h"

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
        return "Choose an install folder and desktop shortcut options.";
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
    /* Map extractor 0..100 into overall 10..70. */
    if (percent < 0)
        percent = 0;
    if (percent > 100)
        percent = 100;
    int mapped = 10 + (percent * 60) / 100;
    report_progress(bridge, mapped, stage && stage[0] ? stage : "Extracting game assets...");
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

    WizardProgressBridge bridge = {state, on_progress, progress_userdata};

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

    const char *effective_edition =
        (desc->editions && desc->edition_count > 0 && state->edition_key[0]) ? state->edition_key : NULL;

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

    if (desc->extract_media) {
        report_progress(&bridge, 10, "Extracting game assets...");
        if (!desc->extract_media(state->media_path,
                                 stage_dir,
                                 effective_edition,
                                 extract_progress_forward,
                                 &bridge,
                                 err,
                                 sizeof err,
                                 desc->userdata)) {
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

    report_progress(&bridge, 95, "Registering shortcuts...");
    if (state->create_desktop_shortcut || state->create_menu_shortcut) {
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
