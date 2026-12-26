/* SPDX-License-Identifier: MIT */
/* The wizard install pipeline. It writes the program files the install manifest names and never
 * touches user/. */

#include "shimmy/wizard.h"
#include "shimmy/desktop.h"
#include "shimmy/manifest.h"
#include "shimmy/paths.h"
#include "shimmy_fs.h"
#include "shimmy_format.h"

#include <stdio.h>
#include <string.h>

typedef struct {
    ShimmyWizardState *state;
    ShimmyProgressFn cb;
    void *userdata;
} WizardProgressBridge;

static void report_progress(WizardProgressBridge *bridge, int percent, const char *stage)
{
    bridge->state->progress_percent = percent;
    shimmy_format_clip(bridge->state->progress_stage, sizeof bridge->state->progress_stage, "%s", stage);
    if (bridge->cb) {
        bridge->cb(percent, bridge->state->progress_stage, bridge->userdata);
    }
}

static bool fail_install(ShimmyWizardState *state, const char *what, const char *cause)
{
    if (snprintf(state->error_message, sizeof state->error_message, "%.150s: %.300s", what,
                 cause && cause[0] ? cause : "unknown error") < 0) {
        state->error_message[0] = '\0';
    }
    state->install_running = false;
    state->step = SHIMMY_STEP_COMPLETE;
    return false;
}

#define PROGRAM_FILES_MAX 5

/* Lists the program files that exist under the install folder, named from it. False when a name does
 * not fit, since a manifest without that file would leave it behind. */
static bool collect_program_files(const ShimmyWizardState *state, char names[PROGRAM_FILES_MAX][512],
                                  size_t *count)
{
    const ShimmyGameDescriptor *desc = state->desc;
    char exe_path[SHIMMY_PATH_MAX];
    size_t n = 0;
    bool fits = true;
    if (shimmy_desktop_clean_binary_path(desc, state->install_dir, exe_path, sizeof exe_path)) {
        const char *rel = exe_path + strlen(state->install_dir);
        while (*rel == '/' || *rel == '\\') {
            ++rel;
        }
        fits = shimmy_format(names[n++], sizeof names[0], "%s", rel);
    }
    if (desc->id && desc->id[0]) {
        fits = shimmy_format(names[n++], sizeof names[0], "%s.png", desc->id) && fits;
        fits = shimmy_format(names[n++], sizeof names[0], "%s.ico", desc->id) && fits;
    }
    shimmy_format_clip(names[n++], sizeof names[0], "%s", "version.txt");
    shimmy_format_clip(names[n++], sizeof names[0], "%s", SHIMMY_PORTABLE_MARKER);
    size_t kept = 0;
    for (size_t i = 0; i < n; ++i) {
        char full[SHIMMY_PATH_MAX];
        if (shimmy_fs_join(full, sizeof full, state->install_dir, names[i]) && shimmy_fs_exists(full)) {
            if (kept != i) {
                memcpy(names[kept], names[i], sizeof names[0]);
            }
            ++kept;
        }
    }
    *count = kept;
    return fits;
}

static bool write_manifest(const ShimmyWizardState *state, char *err, size_t err_cap)
{
    const ShimmyGameDescriptor *desc = state->desc;
    char names[PROGRAM_FILES_MAX][512];
    const char *files[PROGRAM_FILES_MAX];
    size_t count = 0;
    if (!collect_program_files(state, names, &count)) {
        if (err_cap) {
            shimmy_format_clip(err, err_cap, "a program file name is too long to record");
        }
        return false;
    }
    for (size_t i = 0; i < count; ++i) {
        files[i] = names[i];
    }

    ShimmyManifest m;
    shimmy_manifest_init(&m);
    if (!shimmy_format(m.game_id, sizeof m.game_id, "%s", desc->id ? desc->id : "") ||
        !shimmy_format(m.version, sizeof m.version, "%s", desc->version ? desc->version : "")) {
        if (err_cap) {
            shimmy_format_clip(err, err_cap, "the game id or version is too long to record");
        }
        shimmy_manifest_free(&m);
        return false;
    }
    m.portable = state->portable_mode;
    if (err_cap) {
        shimmy_format_clip(err, err_cap, "out of memory");
    }
    bool ok = shimmy_manifest_set_binary_files(&m, files, count) &&
              shimmy_manifest_save(state->install_dir, &m, err, err_cap);
    shimmy_manifest_free(&m);
    return ok;
}

/* Answers false with the cause when the folder holds a manifest this build cannot read. */
static bool manifest_readable(const char *install_dir, char *err, size_t err_cap)
{
    ShimmyManifest m;
    shimmy_manifest_init(&m);
    ShimmyManifestLoad loaded = shimmy_manifest_load(install_dir, &m, err, err_cap);
    shimmy_manifest_free(&m);
    return loaded != SHIMMY_MANIFEST_INVALID;
}

bool shimmy_wizard_execute_install(ShimmyWizardState *state,
                                   ShimmyProgressFn on_progress,
                                   void *progress_userdata)
{
    if (!state || !state->desc) {
        return false;
    }

    const ShimmyGameDescriptor *desc = state->desc;
    state->step = SHIMMY_STEP_INSTALL;
    state->install_running = true;
    state->install_succeeded = false;
    state->error_message[0] = '\0';
    state->save_notice[0] = '\0';
    state->progress_percent = 0;
    state->progress_stage[0] = '\0';

    WizardProgressBridge bridge = {state, on_progress, progress_userdata};
    char err[256] = {0};

    if (!state->install_dir[0]) {
        return fail_install(state, "Cannot install", "choose an install folder first");
    }
    if (!manifest_readable(state->install_dir, err, sizeof err)) {
        return fail_install(state, "Uninstall the earlier version first, its saves can be kept", err);
    }

    report_progress(&bridge, 10, "Preparing install directory...");
    if (!shimmy_desktop_mkdir_p(state->install_dir, err, sizeof err)) {
        return fail_install(state, "Failed to create install folder", err);
    }
    const bool was_portable = shimmy_paths_detect_mode(state->install_dir) == SHIMMY_INSTALL_PORTABLE;

    report_progress(&bridge, 30, "Installing standalone game binary...");
    if (desc->install_binary && !desc->install_binary(desc, state->install_dir, err, sizeof err, desc->userdata)) {
        return fail_install(state, "Failed to install game binary", err);
    }
    if (!shimmy_desktop_clean_binary_path(desc, state->install_dir, state->installed_binary_path,
                                          sizeof state->installed_binary_path)) {
        return fail_install(state, "Failed to name the game binary", "path too long or no executable name");
    }

    /* Save the embedded game_icon_png as <id>.png for the uninstaller
     * sidebar and the Linux .desktop. A Windows .lnk needs an .ico (Explorer shows a blank page
     * for a PNG), so Windows writes <id>.ico beside it and the shortcut points at the .ico. */
#if defined(_WIN32)
    const bool icon_as_ico = true;
#else
    const bool icon_as_ico = false;
#endif
    if (desc->game_icon_png && desc->game_icon_png_size > 0 &&
        !shimmy_desktop_save_install_icons(state->install_dir, desc->id, desc->game_icon_png, desc->game_icon_png_size,
                                           icon_as_ico, state->installed_icon_path, sizeof state->installed_icon_path,
                                           err, sizeof err)) {
        return fail_install(state, "Failed to save the game icon", err);
    }

    report_progress(&bridge, 70, "Writing version marker...");
    if (desc->version && desc->version[0] &&
        !shimmy_write_version_file(state->install_dir, desc->version, err, sizeof err)) {
        return fail_install(state, "Failed to write version.txt", err);
    }

    int notice_n;
    if (state->portable_mode) {
        report_progress(&bridge, 85, "Writing portable marker...");
        if (!shimmy_paths_write_portable_marker(state->install_dir, err, sizeof err)) {
            return fail_install(state, "Failed to write portable.txt", err);
        }
        notice_n = snprintf(state->save_notice, sizeof state->save_notice,
                            was_portable ? "Portable mode stays on. Saves are kept in %.500s/user."
                                         : "Portable mode is on. Saves are kept in %.500s/user.",
                            state->install_dir);
    } else {
        /* A marker that stays would keep the game in Portable mode against the player's choice. */
        char marker[SHIMMY_PATH_MAX];
        if (!shimmy_fs_join(marker, sizeof marker, state->install_dir, SHIMMY_PORTABLE_MARKER) ||
            !shimmy_fs_remove_file(marker)) {
            return fail_install(state, "Failed to leave Portable mode", "cannot remove portable.txt");
        }
        char std_user[SHIMMY_PATH_MAX];
        if (!shimmy_desktop_user_data_dir(desc->id, std_user, sizeof std_user)) {
            shimmy_format_clip(std_user, sizeof std_user, "the per user data folder");
        }
        if (was_portable) {
            notice_n = snprintf(state->save_notice, sizeof state->save_notice,
                                "Portable mode is off. Saves now go to %.250s. Saves from portable play stay in "
                                "%.250s/user and are not moved.",
                                std_user, state->install_dir);
        } else {
            notice_n = snprintf(state->save_notice, sizeof state->save_notice, "Saves are kept in %.500s.", std_user);
        }
        if (state->create_desktop_shortcut || state->create_menu_shortcut) {
            report_progress(&bridge, 85, "Registering shortcuts...");
            bool ok = desc->register_shortcuts
                          ? desc->register_shortcuts(desc, state->install_dir, state->installed_binary_path,
                                                     state->installed_icon_path, state->create_desktop_shortcut,
                                                     state->create_menu_shortcut, err, sizeof err, desc->userdata)
                          : shimmy_desktop_register_shortcuts(desc, state->install_dir, state->installed_binary_path,
                                                              state->installed_icon_path,
                                                              state->create_desktop_shortcut,
                                                              state->create_menu_shortcut, err, sizeof err);
            if (!ok) {
                return fail_install(state, "Failed to register shortcuts", err);
            }
        }
    }
    if (notice_n < 0) {
        state->save_notice[0] = '\0';
    }

    /* The manifest is written last, so it names the files that exist now. */
    if (!write_manifest(state, err, sizeof err)) {
        return fail_install(state, "Failed to write install-manifest.json", err);
    }

    report_progress(&bridge, 100, "Installation complete.");
    state->install_running = false;
    state->install_succeeded = true;
    shimmy_wizard_refresh_version(state);
    state->step = SHIMMY_STEP_COMPLETE;
    return true;
}
