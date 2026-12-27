/* SPDX-License-Identifier: MIT */
/* Uninstall dialog: Keep User Data or Remove Everything, the plan listed path by path, then
 * Uninstall on a worker thread. The model is platform independent. */

#include "shimmy/dialog.h"
#include "shimmy/uninstall.h"
#include "shimmy_fs.h"
#include "shimmy_uninstall_ui.h"
#include "shimmy_format.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/** Plans again for the chosen option and lists the plan. */
static void rebuild_plan(ShimmyDialogModel *m)
{
    ShimmyUninstallDialog *d = (ShimmyUninstallDialog *)m->userdata;
    ShimmyUninstallChoice choice =
        m->choice == 1 ? SHIMMY_UNINSTALL_REMOVE_EVERYTHING : SHIMMY_UNINSTALL_KEEP_USER_DATA;
    d->plan_error[0] = '\0';
    d->plan_ok = shimmy_uninstall_plan(d->desc, &d->paths, choice, &d->env, &d->plan, d->plan_error,
                                       sizeof d->plan_error);
    if (d->plan_ok) {
        int n = snprintf(d->body, sizeof d->body, "%s install in %s\n\n", shimmy_install_mode_name(d->paths.mode),
                         d->paths.install_dir);
        if (n > 0 && (size_t)n < sizeof d->body) {
            shimmy_uninstall_format_plan(&d->plan, d->body + n, sizeof d->body - (size_t)n);
        }
        m->status[0] = '\0';
        m->status_is_error = false;
    } else {
        shimmy_format_clip(d->body, sizeof d->body, "%s", d->plan_error);
        shimmy_format_clip(m->status, sizeof m->status, "This folder cannot be uninstalled.");
        m->status_is_error = true;
    }
    m->buttons[1].enabled = d->plan_ok;
}

/** Removes the files on the worker thread. */
static void uninstall_work(ShimmyDialogModel *m)
{
    ShimmyUninstallDialog *d = (ShimmyUninstallDialog *)m->userdata;
    d->succeeded = shimmy_uninstall_execute(&d->plan, &d->result);
    d->ran = true;
}

/** Says what was removed. */
static void uninstall_done(ShimmyDialogModel *m)
{
    ShimmyUninstallDialog *d = (ShimmyUninstallDialog *)m->userdata;
    const char *title = (d->desc && d->desc->title) ? d->desc->title : "The game";
    if (d->succeeded) {
        shimmy_format_clip(m->heading, sizeof m->heading, "%s is uninstalled", title);
        shimmy_format_clip(m->status, sizeof m->status, "Removed %zu, kept %zu.", d->result.removed, d->result.kept);
        m->status_is_error = false;
        m->link_url = shimmy_support_url(d->desc);
    } else {
        shimmy_format_clip(m->heading, sizeof m->heading, "%s is partly uninstalled", title);
        shimmy_format_clip(m->status, sizeof m->status, "%zu could not be removed: %.200s", d->result.failed,
                           d->result.first_error);
        m->status_is_error = true;
    }
    m->choice_count = 0;
    m->buttons[0] = (ShimmyDialogButton){"Close", SHIMMY_UNINSTALL_BTN_CLOSE, true, true};
    m->button_count = 1;
}

/** Takes a button of the uninstall dialog. */
static ShimmyDialogAfter uninstall_on_button(ShimmyDialogModel *m, int id, ShimmyDialogHost *host)
{
    (void)host;
    ShimmyUninstallDialog *d = (ShimmyUninstallDialog *)m->userdata;
    if (id == SHIMMY_UNINSTALL_BTN_UNINSTALL && d->plan_ok && !d->ran) {
        shimmy_format_clip(m->status, sizeof m->status, "Removing files...");
        m->status_is_error = false;
        return SHIMMY_DIALOG_RUN_WORK;
    }
    return SHIMMY_DIALOG_CLOSE;
}

/* The largest installed icon the sidebar reads. A 256 by 256 RGBA PNG is far smaller. */
#define SHIMMY_INSTALLED_ICON_MAX ((size_t)8 * 1024 * 1024)

/** The longest file name of an installed icon. */
enum { ICON_NAME_BYTES = 256 };

/** Points the sidebar brand at <install_dir>/<id>.png when the install saved one. */
static void load_installed_icon(ShimmyUninstallDialog *d)
{
    static const uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    bool named = d->desc && d->desc->id && d->desc->id[0];
    if (!named || !d->paths.install_dir[0]) {
        return;
    }
    char leaf[ICON_NAME_BYTES];
    int n = snprintf(leaf, sizeof leaf, "%s.png", d->desc->id);
    char path[SHIMMY_PATHS_MAX];
    if (n < 0 || (size_t)n >= sizeof leaf || !shimmy_fs_join(path, sizeof path, d->paths.install_dir, leaf)) {
        return;
    }
    uint8_t *png = NULL;
    size_t size = 0;
    if (!shimmy_fs_read_all(path, SHIMMY_INSTALLED_ICON_MAX, &png, &size)) {
        return;
    }
    if (size < sizeof sig || memcmp(png, sig, sizeof sig) != 0) {
        free(png);
        return;
    }
    d->installed_icon_png = png;
    d->brand.game_icon_png = png;
    d->brand.game_icon_png_size = size;
}

/** Frees what the dialog loaded. */
void shimmy_uninstall_dialog_release(ShimmyUninstallDialog *d)
{
    if (!d) {
        return;
    }
    free(d->installed_icon_png);
    d->installed_icon_png = NULL;
    if (d->desc) {
        d->brand.game_icon_png = d->desc->game_icon_png;
        d->brand.game_icon_png_size = d->desc->game_icon_png_size;
    }
}

/** Fills the dialog model for one install. */
void shimmy_uninstall_dialog_init(ShimmyUninstallDialog *d,
                                  ShimmyDialogModel *m,
                                  const ShimmyGameDescriptor *desc,
                                  const ShimmyPaths *paths,
                                  const ShimmyUninstallEnv *env)
{
    memset(d, 0, sizeof *d);
    memset(m, 0, sizeof *m);
    d->desc = desc;
    d->paths = *paths;
    d->env = *env;
    const char *title = (desc && desc->title) ? desc->title : "Game";
    if (desc) {
        d->brand = *desc;
        load_installed_icon(d);
        m->desc = &d->brand;
    }
    m->userdata = d;
    m->on_button = uninstall_on_button;
    m->on_choice = rebuild_plan;
    m->work = uninstall_work;
    m->work_done = uninstall_done;
    shimmy_format_clip(m->window_title, sizeof m->window_title, "Uninstall %s", title);
    shimmy_format_clip(m->caption, sizeof m->caption, "Uninstall");
    shimmy_format_clip(m->heading, sizeof m->heading, "Uninstall %s", title);
    if (paths->mode == SHIMMY_INSTALL_PORTABLE) {
        shimmy_format_clip(m->summary, sizeof m->summary,
                           "Portable copy. Only this folder is touched.\nKeep User Data leaves the user folder and saves in place.");
    } else {
        shimmy_format_clip(m->summary, sizeof m->summary,
                           "Removes the game, its shortcuts and its menu icon.\nKeep User Data leaves saves, settings and mods.");
    }
    m->choices[0] = "Keep User Data (saves, settings, mods, crash reports)";
    m->choices[1] = "Remove Everything, including user data";
    m->choice_count = 2;
    m->choice = 0;
    m->body = d->body;
    m->buttons[0] = (ShimmyDialogButton){"Cancel", SHIMMY_UNINSTALL_BTN_CANCEL, false, true};
    m->buttons[1] = (ShimmyDialogButton){"Uninstall", SHIMMY_UNINSTALL_BTN_UNINSTALL, true, true};
    m->button_count = 2;
    rebuild_plan(m);
}

/** Shows the uninstall dialog. */
int shimmy_uninstall_run_gui(const ShimmyGameDescriptor *desc, const ShimmyPaths *paths)
{
    return shimmy_uninstall_run_gui_choice(desc, paths, SHIMMY_UNINSTALL_KEEP_USER_DATA);
}

/** Shows the dialog with a choice preselected. */
int shimmy_uninstall_run_gui_choice(const ShimmyGameDescriptor *desc,
                                    const ShimmyPaths *paths,
                                    ShimmyUninstallChoice choice)
{
    if (!desc || !paths) {
        return 1;
    }
    ShimmyUninstallDialog *d = (ShimmyUninstallDialog *)malloc(sizeof *d);
    if (!d) {
        return 1;
    }
    ShimmyUninstallEnv env;
    memset(&env, 0, sizeof env);
    shimmy_paths_env_current(&env.path_env);
    ShimmyDialogModel m;
    shimmy_uninstall_dialog_init(d, &m, desc, paths, &env);
    if (choice == SHIMMY_UNINSTALL_REMOVE_EVERYTHING) {
        m.choice = 1;
        m.on_choice(&m);
    }
    int rc = shimmy_dialog_run(&m);
    if (rc == 0 && d->ran && !d->succeeded) {
        rc = 1;
    }
    shimmy_uninstall_dialog_release(d);
    free(d);
    return rc;
}
