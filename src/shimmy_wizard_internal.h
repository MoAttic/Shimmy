/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_WIZARD_INTERNAL_H
#define SHIMMY_WIZARD_INTERNAL_H

#include "shimmy/shimmy.h"
#include "shimmy/wizard.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef int (*ShimmyRunGuiFn)(const ShimmyGameDescriptor *desc);

/* The seam behind the GUI route of shimmy_installer_main. Tests install a fake so no window opens.
 * NULL restores shimmy_run_gui. */
void shimmy_installer_set_gui_runner(ShimmyRunGuiFn run_gui);

/* Copies the state a worker thread works on into the state a window shows. The window owns the log
 * scroll and the launch checkbox, so both stay. The caller holds the lock that guards work. */
void shimmy_wizard_publish(ShimmyWizardState *view, const ShimmyWizardState *work);

#ifdef __cplusplus
}
#endif

#endif
