/* SPDX-License-Identifier: MIT */
#include "shimmy/shimmy.h"

#include <ctype.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    unsigned long major;
    unsigned long minor;
    unsigned long patch;
    unsigned long commits;
    bool has_prerelease;
    char prerelease[64];
    bool valid;
} ParsedVersion;

static bool parse_ulong(const char **p, unsigned long *out)
{
    if (!isdigit((unsigned char)**p))
        return false;
    unsigned long v = 0;
    while (isdigit((unsigned char)**p)) {
        unsigned digit = (unsigned)(**p - '0');
        if (v > (ULONG_MAX - digit) / 10ul)
            return false;
        v = v * 10ul + digit;
        ++(*p);
    }
    *out = v;
    return true;
}

static ParsedVersion parse_version(const char *s)
{
    ParsedVersion pv;
    memset(&pv, 0, sizeof pv);
    if (!s || !s[0])
        return pv;
    while (*s == ' ' || *s == '\t')
        ++s;
    if (*s == 'v' || *s == 'V')
        ++s;
    if (!parse_ulong(&s, &pv.major) || *s != '.')
        return pv;
    ++s;
    if (!parse_ulong(&s, &pv.minor))
        return pv;
    if (*s == '.') {
        ++s;
        if (!parse_ulong(&s, &pv.patch))
            return pv;
    }
    if (*s == '-') {
        ++s;
        pv.has_prerelease = true;
        size_t i = 0;
        while (*s && *s != '+' && !isspace((unsigned char)*s)) {
            if (i + 1 < sizeof pv.prerelease)
                pv.prerelease[i++] = *s;
            ++s;
        }
        pv.prerelease[i] = '\0';
    }
    if (*s == '+') {
        ++s;
        unsigned long commits = 0;
        if (parse_ulong(&s, &commits))
            pv.commits = commits;
    }
    pv.valid = true;
    return pv;
}

static int compare_parsed(const ParsedVersion *a, const ParsedVersion *b)
{
    if (a->major != b->major)
        return a->major < b->major ? -1 : 1;
    if (a->minor != b->minor)
        return a->minor < b->minor ? -1 : 1;
    if (a->patch != b->patch)
        return a->patch < b->patch ? -1 : 1;
    if (a->has_prerelease != b->has_prerelease)
        return a->has_prerelease ? -1 : 1;
    if (a->has_prerelease) {
        int c = strcmp(a->prerelease, b->prerelease);
        if (c != 0)
            return c < 0 ? -1 : 1;
    }
    if (a->commits != b->commits)
        return a->commits < b->commits ? -1 : 1;
    return 0;
}

ShimmyVersionSummary shimmy_compare_versions(const char *installed, const char *target)
{
    if (!installed || !installed[0]) {
        ShimmyVersionSummary s = {SHIMMY_VER_FRESH, SHIMMY_TONE_POSITIVE, "Fresh install"};
        return s;
    }
    if (!target || !target[0]) {
        ShimmyVersionSummary s = {SHIMMY_VER_UNKNOWN, SHIMMY_TONE_NEUTRAL, "Version unknown"};
        return s;
    }
    ParsedVersion a = parse_version(installed);
    ParsedVersion b = parse_version(target);
    if (!a.valid || !b.valid) {
        if (strcmp(installed, target) == 0) {
            ShimmyVersionSummary s = {SHIMMY_VER_SAME, SHIMMY_TONE_NEUTRAL, "Reinstall same version"};
            return s;
        }
        ShimmyVersionSummary s = {SHIMMY_VER_UNKNOWN, SHIMMY_TONE_NEUTRAL, "Version differs"};
        return s;
    }
    int cmp = compare_parsed(&a, &b);
    if (cmp < 0) {
        ShimmyVersionSummary s = {SHIMMY_VER_UPGRADE, SHIMMY_TONE_POSITIVE, "Upgrade"};
        return s;
    }
    if (cmp > 0) {
        ShimmyVersionSummary s = {SHIMMY_VER_DOWNGRADE, SHIMMY_TONE_WARNING, "Downgrade"};
        return s;
    }
    if (strcmp(installed, target) != 0) {
        ShimmyVersionSummary s = {SHIMMY_VER_SAME, SHIMMY_TONE_NEUTRAL, "Update build"};
        return s;
    }
    ShimmyVersionSummary s = {SHIMMY_VER_SAME, SHIMMY_TONE_NEUTRAL, "Reinstall same version"};
    return s;
}

ShimmyPlatform shimmy_platform_current(void)
{
#if defined(_WIN32)
    return SHIMMY_PLATFORM_WINDOWS;
#elif defined(__ANDROID__)
    return SHIMMY_PLATFORM_ANDROID;
#else
    return SHIMMY_PLATFORM_LINUX;
#endif
}
