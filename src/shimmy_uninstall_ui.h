/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_UNINSTALL_UI_H
#define SHIMMY_UNINSTALL_UI_H

#include "shimmy/dialog.h"
#include "shimmy/uninstall.h"

/** The longest cause and plan listing the dialog shows. */
#define SHIMMY_UNINSTALL_CAUSE_MAX 512
#define SHIMMY_UNINSTALL_BODY_MAX 8192

/** The ids of the buttons. */
enum {
    SHIMMY_UNINSTALL_BTN_CANCEL = 1,
    SHIMMY_UNINSTALL_BTN_UNINSTALL = 2,
    SHIMMY_UNINSTALL_BTN_CLOSE = 3
};

/** What one uninstall dialog holds. */
typedef struct {
    const ShimmyGameDescriptor *desc;
    /* The sidebar brand: desc with game_icon_png set to <install_dir>/<id>.png when the install
     * saved one, so the sidebar shows the game's own icon. */
    ShimmyGameDescriptor brand;
    uint8_t *installed_icon_png;
    ShimmyPaths paths;
    ShimmyUninstallEnv env;
    ShimmyUninstallPlan plan;
    bool plan_ok;
    char plan_error[SHIMMY_UNINSTALL_CAUSE_MAX];
    char body[SHIMMY_UNINSTALL_BODY_MAX];
    ShimmyUninstallResult result;
    bool ran;
    bool succeeded;
} ShimmyUninstallDialog;

/* Shows the dialog with choice preselected. */
int shimmy_uninstall_run_gui_choice(const ShimmyGameDescriptor *desc,
                                    const ShimmyPaths *paths,
                                    ShimmyUninstallChoice choice);

/* Fills the dialog model for one install. d must outlive m. The sidebar shows the icon saved at
 * <install_dir>/<id>.png when it is a PNG, else the descriptor's own game icon. */
void shimmy_uninstall_dialog_init(ShimmyUninstallDialog *d,
                                  ShimmyDialogModel *m,
                                  const ShimmyGameDescriptor *desc,
                                  const ShimmyPaths *paths,
                                  const ShimmyUninstallEnv *env);

/* Frees what init loaded. d may be initialised again afterwards. */
void shimmy_uninstall_dialog_release(ShimmyUninstallDialog *d);

#endif
