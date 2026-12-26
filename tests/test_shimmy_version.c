/* SPDX-License-Identifier: MIT */
#include "shimmy/shimmy.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void check(bool cond, const char *msg)
{
    if (!cond) {
        (void)fprintf(stderr, "FAIL: %s\n", msg);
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

    /* SemVer 2.0 prerelease ordering: numeric identifiers compare as numbers. */
    s = shimmy_compare_versions("0.1.0-beta.2", "0.1.0-beta.10");
    check(s.relation == SHIMMY_VER_UPGRADE, "beta.2 sorts below beta.10");

    s = shimmy_compare_versions("0.1.0-beta.10", "0.1.0-beta.2");
    check(s.relation == SHIMMY_VER_DOWNGRADE, "beta.10 sorts above beta.2");

    s = shimmy_compare_versions("1.0.0-alpha.1", "1.0.0-alpha.beta");
    check(s.relation == SHIMMY_VER_UPGRADE, "numeric identifier sorts below alphanumeric");

    s = shimmy_compare_versions("1.0.0-alpha.beta", "1.0.0-alpha.1");
    check(s.relation == SHIMMY_VER_DOWNGRADE, "alphanumeric identifier sorts above numeric");

    s = shimmy_compare_versions("1.0.0-rc.1", "1.0.0-rc.1.0");
    check(s.relation == SHIMMY_VER_UPGRADE, "shorter prefix sorts lower");

    s = shimmy_compare_versions("1.0.0-rc.1.0", "1.0.0-rc.1");
    check(s.relation == SHIMMY_VER_DOWNGRADE, "longer set sorts higher when prefix equal");

    s = shimmy_compare_versions("1.0.0-alpha", "1.0.0-alpha.1");
    check(s.relation == SHIMMY_VER_UPGRADE, "alpha sorts below alpha.1");

    s = shimmy_compare_versions("1.0.0-alpha.9", "1.0.0-beta");
    check(s.relation == SHIMMY_VER_UPGRADE, "alpha.9 sorts below beta");

    s = shimmy_compare_versions("1.0.0-beta.11", "1.0.0-rc.1");
    check(s.relation == SHIMMY_VER_UPGRADE, "beta.11 sorts below rc.1");

    s = shimmy_compare_versions("1.0.0-beta.99999999999999999999999", "1.0.0-beta.100000000000000000000000");
    check(s.relation == SHIMMY_VER_UPGRADE, "huge numeric identifiers compare without overflow");

    s = shimmy_compare_versions("1.0.0-beta.2", "1.0.0-beta.2");
    check(s.relation == SHIMMY_VER_SAME, "equal prerelease is same");

    ShimmyPlatform plat = shimmy_platform_current();
#if defined(_WIN32)
    check(plat == SHIMMY_PLATFORM_WINDOWS, "platform windows");
#else
    check(plat == SHIMMY_PLATFORM_LINUX, "platform linux");
#endif

    /* Display title: the game title, or neutral copy, never the library name. */
    check(strcmp(shimmy_display_title(NULL), "Game") == 0, "NULL descriptor shows Game");
    ShimmyGameDescriptor td;
    memset(&td, 0, sizeof td);
    check(strcmp(shimmy_display_title(&td), "Game") == 0, "untitled descriptor shows Game");
    td.title = "";
    check(strcmp(shimmy_display_title(&td), "Game") == 0, "empty title shows Game");
    td.title = "MonkeyWars";
    check(strcmp(shimmy_display_title(&td), "MonkeyWars") == 0, "the game title shows");

    /* Support link: the descriptor override wins, NULL or empty falls back to the default page. */
    check(strcmp(SHIMMY_DEFAULT_SUPPORT_URL, "https://ko-fi.com/moalawi") == 0, "default support page is ko-fi");
    check(strcmp(shimmy_support_url(NULL), SHIMMY_DEFAULT_SUPPORT_URL) == 0, "NULL descriptor uses the default");
    ShimmyGameDescriptor sd;
    memset(&sd, 0, sizeof sd);
    check(strcmp(shimmy_support_url(&sd), SHIMMY_DEFAULT_SUPPORT_URL) == 0, "unset support_url uses the default");
    sd.support_url = "";
    check(strcmp(shimmy_support_url(&sd), SHIMMY_DEFAULT_SUPPORT_URL) == 0, "empty support_url uses the default");
    sd.support_url = "https://example.org/support-this-port";
    check(shimmy_support_url(&sd) == sd.support_url, "a descriptor support_url overrides the default");

    puts("shimmy_version tests passed.");
    return 0;
}
