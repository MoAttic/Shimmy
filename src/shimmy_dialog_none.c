/* SPDX-License-Identifier: MIT */
/* Dialog entry for builds with SHIMMY_BUILD_GUI=OFF. The engines still run and print their
 * results. Only the window is missing. */

#include "shimmy/dialog.h"

#include <stdio.h>

int shimmy_dialog_run(ShimmyDialogModel *m)
{
    fprintf(stderr, "shimmy: %s: this build has no GUI (SHIMMY_BUILD_GUI=OFF)\n",
            (m && m->heading[0]) ? m->heading : "dialog");
    return 1;
}
