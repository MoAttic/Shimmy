/* SPDX-License-Identifier: MIT */
#include "shimmy/shimmy.h"

#include <stdio.h>
#include <stdlib.h>

static void check(bool cond, const char *msg)
{
    if (!cond) {
        fprintf(stderr, "FAIL: %s\n", msg);
        exit(1);
    }
}

int main(void)
{
    ShimmyVersionSummary s;

    s = shimmy_compare_versions(NULL, "1.0.0");
    check(s.relation == SHIMMY_VER_FRESH && s.tone == SHIMMY_TONE_POSITIVE, "fresh install");

    s = shimmy_compare_versions("1.0.0", "1.0.1");
    check(s.relation == SHIMMY_VER_UPGRADE && s.tone == SHIMMY_TONE_POSITIVE, "patch upgrade");

    s = shimmy_compare_versions("1.0.3+452.gbb935e4", "1.0.3+459.g5c2615d");
    check(s.relation == SHIMMY_VER_UPGRADE && s.tone == SHIMMY_TONE_POSITIVE, "commit count upgrade");

    s = shimmy_compare_versions("0.1.0-beta.1", "0.1.0");
    check(s.relation == SHIMMY_VER_UPGRADE && s.tone == SHIMMY_TONE_POSITIVE, "prerelease to stable upgrade");

    s = shimmy_compare_versions("1.0.0", "1.0.0");
    check(s.relation == SHIMMY_VER_SAME && s.tone == SHIMMY_TONE_NEUTRAL, "same version reinstall");

    s = shimmy_compare_versions("1.2.0", "1.1.0");
    check(s.relation == SHIMMY_VER_DOWNGRADE && s.tone == SHIMMY_TONE_WARNING, "downgrade warning");

    puts("shimmy_version tests passed.");
    return 0;
}
