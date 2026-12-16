/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_UNINSTALL_UI_H
#define SHIMMY_UNINSTALL_UI_H

#include "shimmy/dialog.h"
#include "shimmy/uninstall.h"

enum {
    SHIMMY_UNINSTALL_BTN_CANCEL = 1,
    SHIMMY_UNINSTALL_BTN_UNINSTALL = 2,
    SHIMMY_UNINSTALL_BTN_CLOSE = 3
};

typedef struct {
    const ShimmyGameDescriptor *desc;
    ShimmyPaths paths;
    ShimmyUninstallEnv env;
    ShimmyUninstallPlan plan;
    bool plan_ok;
    char plan_error[512];
    char body[8192];
    ShimmyUninstallResult result;
    bool ran;
    bool succeeded;
} ShimmyUninstallDialog;

/* Shows the dialog with choice preselected. */
int shimmy_uninstall_run_gui_choice(const ShimmyGameDescriptor *desc,
                                    const ShimmyPaths *paths,
                                    ShimmyUninstallChoice choice);

/* Fills the dialog model for one install. d must outlive m. */
void shimmy_uninstall_dialog_init(ShimmyUninstallDialog *d,
                                  ShimmyDialogModel *m,
                                  const ShimmyGameDescriptor *desc,
                                  const ShimmyPaths *paths,
                                  const ShimmyUninstallEnv *env);

#endif
