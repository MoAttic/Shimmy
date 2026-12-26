/* SPDX-License-Identifier: MIT */
/* Platform services a dialog button handler calls through its host. */

#include "shimmy/dialog.h"
#include "shimmy_format.h"

#include <stdio.h>

bool shimmy_dialog_copy_text(ShimmyDialogHost *host, const char *text)
{
    return host && host->copy_text && host->copy_text(host, text);
}

bool shimmy_dialog_open_folder(ShimmyDialogHost *host, const char *path)
{
    return host && host->open_folder && host->open_folder(host, path);
}

bool shimmy_dialog_open_url(ShimmyDialogHost *host, const char *url)
{
    return host && host->open_url && host->open_url(host, url);
}

bool shimmy_dialog_open_link(ShimmyDialogModel *m, ShimmyDialogHost *host)
{
    if (!m || !m->link_url || !m->link_url[0]) {
        return false;
    }
    if (shimmy_dialog_open_url(host, m->link_url)) {
        return true;
    }
    shimmy_format_clip(m->status, sizeof m->status, "No browser opened. Visit %.200s", m->link_url);
    m->status_is_error = true;
    return false;
}
