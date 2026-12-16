/* SPDX-License-Identifier: MIT */
#include "shimmy/shimmy.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
    check(s.relation == SHIMMY_VER_FRESH && s.tone == SHIMMY_TONE_POSITIVE, "fresh install NULL");

    s = shimmy_compare_versions("   \n", "1.0.0");
    check(s.relation == SHIMMY_VER_FRESH && s.tone == SHIMMY_TONE_POSITIVE, "fresh install blank");

    s = shimmy_compare_versions("1.0.0", "1.0.1");
    check(s.relation == SHIMMY_VER_UPGRADE && s.tone == SHIMMY_TONE_POSITIVE, "patch upgrade");

    s = shimmy_compare_versions("1.0.0\n", "v1.2.0");
    check(s.relation == SHIMMY_VER_UPGRADE && s.tone == SHIMMY_TONE_POSITIVE, "minor upgrade with v prefix and newline");

    s = shimmy_compare_versions("1.0.3+452.g1122334", "1.0.3+459.g5566778");
    check(s.relation == SHIMMY_VER_UPGRADE && s.tone == SHIMMY_TONE_POSITIVE, "commit count upgrade");

    s = shimmy_compare_versions("0.1.0-beta.1", "0.1.0");
    check(s.relation == SHIMMY_VER_UPGRADE && s.tone == SHIMMY_TONE_POSITIVE, "prerelease to stable upgrade");

    s = shimmy_compare_versions("1.0.0", "1.0.0");
    check(s.relation == SHIMMY_VER_SAME && s.tone == SHIMMY_TONE_NEUTRAL, "same version reinstall");

    s = shimmy_compare_versions("1.0.0+10.gaaaaaaa", "1.0.0+10.gbbbbbbb");
    check(s.relation == SHIMMY_VER_SAME && s.tone == SHIMMY_TONE_NEUTRAL, "same semver different build tag");

    s = shimmy_compare_versions("1.2.0", "1.1.0");
    check(s.relation == SHIMMY_VER_DOWNGRADE && s.tone == SHIMMY_TONE_WARNING, "downgrade warning");

    s = shimmy_compare_versions("2.0.0", "2.0.0-rc.1");
    check(s.relation == SHIMMY_VER_DOWNGRADE && s.tone == SHIMMY_TONE_WARNING, "stable to prerelease downgrade");

    s = shimmy_compare_versions("nightly-a", "nightly-b");
    check(s.relation == SHIMMY_VER_UNKNOWN && s.tone == SHIMMY_TONE_NEUTRAL, "unparseable differing strings");

    s = shimmy_compare_versions("nightly-a", "nightly-a");
    check(s.relation == SHIMMY_VER_SAME && s.tone == SHIMMY_TONE_NEUTRAL, "unparseable identical strings");

    ShimmyPlatform plat = shimmy_platform_current();
#if defined(_WIN32)
    check(plat == SHIMMY_PLATFORM_WINDOWS, "platform windows");
#else
    check(plat == SHIMMY_PLATFORM_LINUX, "platform linux");
#endif

    puts("shimmy_version tests passed.");
    return 0;
}
