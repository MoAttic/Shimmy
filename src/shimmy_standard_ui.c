/* SPDX-License-Identifier: MIT */
/* The rules of host hotkeys and the strings a player reads. */

#include "shimmy_standard_internal.h"
#include "shimmy_format.h"

#include <stdlib.h>
#include <string.h>

/** Reports every banned host hotkey of one source. */
static void hotkeys(StandardRun *run, const char *rel, const char *text)
{
    for (const char *p = text; *p; ++p) {
        size_t len = shimmy_standard_hotkey(text, p);
        if (!len) {
            continue;
        }
        char message[STANDARD_MESSAGE_BYTES];
        shimmy_format_clip(message, sizeof message, "%.*s is a banned host hotkey", (int)len, p);
        shimmy_standard_report_at(run, rel, "release.hotkey", message,
                                  shimmy_standard_line(text, (size_t)(p - text)));
        p += len - 1;
    }
}

/** Tells whether the line of p is a preprocessor line. */
static bool on_directive(const char *text, const char *p)
{
    while (p > text && p[-1] != '\n') {
        --p;
    }
    return p[strspn(p, " \t\r")] == '#';
}

/** Returns the first toolkit name inside the first len bytes of body, or null, and its length. */
static const char *toolkit_name(const char *body, size_t len, size_t *name_len)
{
    static const char *const names[] = {"shimmy", "cakeunbake"};
    const char *first = NULL;
    for (size_t i = 0; i < sizeof names / sizeof names[0]; ++i) {
        const char *hit = shimmy_standard_find_ci(body, names[i]);
        bool inside = hit && hit + strlen(names[i]) <= body + len;
        bool earlier = !first || hit < first;
        if (inside && earlier) {
            first = hit;
            *name_len = strlen(names[i]);
        }
    }
    return first;
}

/** Reports one literal that shows a toolkit name to the player. */
static void leaked_name(StandardRun *run, const char *rel, const char *text, const char *literal, size_t len)
{
    const char *body = literal + 1;
    size_t body_len = len - 2;
    size_t name_len = 0;
    const char *name = toolkit_name(body, body_len, &name_len);
    if (!name || on_directive(text, literal) || shimmy_standard_path_like(body, body_len)) {
        return;
    }
    char message[STANDARD_MESSAGE_BYTES];
    shimmy_format_clip(message, sizeof message, "the internal name %.*s is in a user facing string", (int)name_len,
                       name);
    shimmy_standard_report_at(run, rel, "release.ui-leak", message,
                              shimmy_standard_line(text, (size_t)(literal - text)));
}

/** Reports every string of one source that names a toolkit. */
static void leaks(StandardRun *run, const char *rel, const char *text)
{
    for (const char *p = text; *p; ++p) {
        size_t len = shimmy_standard_literal(p);
        if (len) {
            leaked_name(run, rel, text, p, len);
            p += len - 1;
        }
    }
}

void shimmy_standard_ui(StandardRun *run)
{
    StandardText text = {0};
    for (size_t i = 0; i < run->files.count && !run->failed; ++i) {
        const char *rel = run->files.items[i];
        if (shimmy_standard_is_source(rel) && shimmy_standard_read(run, rel, &text)) {
            hotkeys(run, rel, text.data);
            leaks(run, rel, text.data);
        }
    }
    free(text.data);
}
