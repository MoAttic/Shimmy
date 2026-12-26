/* SPDX-License-Identifier: MIT */
/* Crash report dialog: Copy Report, Open Folder, Report Issue and Close, branded by the
 * game descriptor. The model and its buttons are platform independent. shimmy_dialog_run shows it. */

#include "shimmy/crash.h"
#include "shimmy/dialog.h"
#include "shimmy_crash_internal.h"
#include "shimmy_crash_ui.h"
#include "shimmy_fs.h"
#include "shimmy_format.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ISSUE_BODY_LIMIT 1800

static const char *pick(const char *a, const char *b, const char *fallback)
{
    if (a && a[0]) {
        return a;
    }
    if (b && b[0]) {
        return b;
    }
    return fallback;
}

static ShimmyDialogAfter crash_on_button(ShimmyDialogModel *m, int id, ShimmyDialogHost *host)
{
    ShimmyCrashDialog *d = (ShimmyCrashDialog *)m->userdata;
    m->status_is_error = false;
    switch (id) {
    case SHIMMY_CRASH_BTN_COPY:
        if (shimmy_dialog_copy_text(host, d->report)) {
            shimmy_format_clip(m->status, sizeof m->status, "Report copied to the clipboard.");
        } else {
            shimmy_format_clip(m->status, sizeof m->status, "The clipboard is not available. The report is in %.200s",
                               d->bundle.report_path);
            m->status_is_error = true;
        }
        return SHIMMY_DIALOG_KEEP_OPEN;
    case SHIMMY_CRASH_BTN_OPEN_FOLDER:
        if (shimmy_dialog_open_folder(host, d->bundle.dir)) {
            shimmy_format_clip(m->status, sizeof m->status, "Opened the crash folder.");
        } else {
            shimmy_format_clip(m->status, sizeof m->status, "Cannot open the folder. It is %.200s", d->bundle.dir);
            m->status_is_error = true;
        }
        return SHIMMY_DIALOG_KEEP_OPEN;
    case SHIMMY_CRASH_BTN_REPORT_ISSUE: {
        if (!d->issue_link[0]) {
            shimmy_format_clip(m->status, sizeof m->status, "This game has no issue page.");
            m->status_is_error = true;
            return SHIMMY_DIALOG_KEEP_OPEN;
        }
        /* The link carries a short body. The full report goes on the clipboard to paste. */
        bool copied = shimmy_dialog_copy_text(host, d->report);
        if (shimmy_dialog_open_url(host, d->issue_link)) {
            shimmy_format_clip(m->status, sizeof m->status, "%s",
                               copied ? "Issue page opened. The full report is on the clipboard."
                            : "Issue page opened. Paste the report from report.txt.");
        } else {
            shimmy_format_clip(m->status, sizeof m->status, "Cannot open the browser. The issue page is %.180s",
                               d->desc && d->desc->issue_url ? d->desc->issue_url : "");
            m->status_is_error = true;
        }
        return SHIMMY_DIALOG_KEEP_OPEN;
    }
    case SHIMMY_CRASH_BTN_CLOSE:
    default:
        return SHIMMY_DIALOG_CLOSE;
    }
}

void shimmy_crash_dialog_init(ShimmyCrashDialog *d,
                              ShimmyDialogModel *m,
                              const ShimmyGameDescriptor *desc,
                              const ShimmyCrashBundle *bundle,
                              const char *report)
{
    memset(d, 0, sizeof *d);
    memset(m, 0, sizeof *m);
    d->desc = desc;
    d->bundle = *bundle;
    d->report = report ? report : "";
    shimmy_crash_issue_link(desc, &bundle->record, d->report, ISSUE_BODY_LIMIT, d->issue_link, sizeof d->issue_link);

    const ShimmyCrashRecord *r = &bundle->record;
    const char *title = pick(desc ? desc->title : NULL, r->title, "The game");
    const char *what = r->seh_code ? pick(r->seh_name, shimmy_crash_exception_name(r->seh_code), "")
                                         : pick(r->signal_name, shimmy_crash_signal_name(r->signal), "");
    m->desc = desc;
    m->userdata = d;
    m->on_button = crash_on_button;
    shimmy_format_clip(m->window_title, sizeof m->window_title, "%.120s Crash Report", title);
    shimmy_format_clip(m->caption, sizeof m->caption, "Crash Report");
    shimmy_format_clip(m->heading, sizeof m->heading, "%.120s closed unexpectedly", title);
    shimmy_format_clip(m->summary, sizeof m->summary, "The game stopped with %.64s. A report was saved on this computer.",
                       what[0] ? what : "an error");
    m->plain = true;
    m->body = d->report;
    bool has_issue = d->issue_link[0] != '\0';
    m->buttons[0] = (ShimmyDialogButton){"Copy Report", SHIMMY_CRASH_BTN_COPY, false, true};
    m->buttons[1] = (ShimmyDialogButton){"Open Folder", SHIMMY_CRASH_BTN_OPEN_FOLDER, false, true};
    if (has_issue) {
        m->buttons[2] = (ShimmyDialogButton){"Report Issue", SHIMMY_CRASH_BTN_REPORT_ISSUE, true, true};
        m->buttons[3] = (ShimmyDialogButton){"Close", SHIMMY_CRASH_BTN_CLOSE, false, true};
        m->button_count = 4;
    } else {
        m->buttons[2] = (ShimmyDialogButton){"Close", SHIMMY_CRASH_BTN_CLOSE, true, true};
        m->button_count = 3;
    }
}

int shimmy_crash_show_report(const ShimmyGameDescriptor *desc, const ShimmyCrashBundle *bundle)
{
    if (!bundle) {
        return 1;
    }
    char *report = (char *)malloc(SHIMMY_CRASH_REPORT_MAX + SHIMMY_CRASH_LOG_TAIL_MAX);
    if (!report) {
        return 1;
    }
    if (shimmy_fs_read_text(bundle->report_path, report, SHIMMY_CRASH_REPORT_MAX + SHIMMY_CRASH_LOG_TAIL_MAX) <= 0) {
        shimmy_crash_format_report(&bundle->record, desc, NULL, report, SHIMMY_CRASH_REPORT_MAX);
    }
    ShimmyCrashDialog *d = (ShimmyCrashDialog *)malloc(sizeof *d);
    ShimmyDialogModel m;
    int rc = 1;
    if (d) {
        shimmy_crash_dialog_init(d, &m, desc, bundle, report);
        rc = shimmy_dialog_run(&m);
        free(d);
    }
    if (rc != 0) {
        (void)fprintf(stderr, "the crash report is in %s\n", bundle->dir);
    }
    free(report);
    return rc;
}
