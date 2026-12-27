/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_CRASH_UI_H
#define SHIMMY_CRASH_UI_H

#include "shimmy/crash.h"
#include "shimmy/dialog.h"

/** The longest issue link the dialog opens. */
#define SHIMMY_CRASH_LINK_MAX 8192

/** The ids of the buttons. */
enum {
    SHIMMY_CRASH_BTN_COPY = 1,
    SHIMMY_CRASH_BTN_OPEN_FOLDER = 2,
    SHIMMY_CRASH_BTN_REPORT_ISSUE = 3,
    SHIMMY_CRASH_BTN_CLOSE = 4
};

/** What one crash dialog holds. */
typedef struct {
    const ShimmyGameDescriptor *desc;
    ShimmyCrashBundle bundle;
    const char *report;
    char issue_link[SHIMMY_CRASH_LINK_MAX];
} ShimmyCrashDialog;

/* Fills the dialog model for one bundle. d must outlive m. */
void shimmy_crash_dialog_init(ShimmyCrashDialog *d,
                              ShimmyDialogModel *m,
                              const ShimmyGameDescriptor *desc,
                              const ShimmyCrashBundle *bundle,
                              const char *report);

#endif
