/* SPDX-License-Identifier: MIT */
#include "shimmy/shimmy.h"
#include "shimmy/desktop.h"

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

static void trim_copy(const char *src, char *dst, size_t dst_cap)
{
    if (!dst || dst_cap == 0)
        return;
    dst[0] = '\0';
    if (!src)
        return;
    while (*src && isspace((unsigned char)*src))
        ++src;
    size_t len = strlen(src);
    while (len > 0 && isspace((unsigned char)src[len - 1]))
        --len;
    if (len >= dst_cap)
        len = dst_cap - 1;
    memcpy(dst, src, len);
    dst[len] = '\0';
}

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
    while (*s && isspace((unsigned char)*s))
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
    char inst_trim[128];
    char targ_trim[128];
    trim_copy(installed, inst_trim, sizeof inst_trim);
    trim_copy(target, targ_trim, sizeof targ_trim);

    if (!inst_trim[0]) {
        ShimmyVersionSummary s = {SHIMMY_VER_FRESH, SHIMMY_TONE_POSITIVE, "Fresh install"};
        return s;
    }
    if (!targ_trim[0]) {
        ShimmyVersionSummary s = {SHIMMY_VER_UNKNOWN, SHIMMY_TONE_NEUTRAL, "Version unknown"};
        return s;
    }
    ParsedVersion a = parse_version(inst_trim);
    ParsedVersion b = parse_version(targ_trim);
    if (!a.valid || !b.valid) {
        if (strcmp(inst_trim, targ_trim) == 0) {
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
    if (strcmp(inst_trim, targ_trim) != 0) {
        ShimmyVersionSummary s = {SHIMMY_VER_SAME, SHIMMY_TONE_NEUTRAL, "Update build"};
        return s;
    }
    ShimmyVersionSummary s = {SHIMMY_VER_SAME, SHIMMY_TONE_NEUTRAL, "Reinstall same version"};
    return s;
}

const ShimmyEdition *shimmy_find_edition(const ShimmyGameDescriptor *desc, const char *key)
{
    if (!desc || !desc->editions || desc->edition_count == 0 || !key || !key[0])
        return NULL;
    for (size_t i = 0; i < desc->edition_count; ++i) {
        if (desc->editions[i].key && strcmp(desc->editions[i].key, key) == 0)
            return &desc->editions[i];
    }
    return NULL;
}

bool shimmy_detect_installed_version(const ShimmyGameDescriptor *desc,
                                     const char *install_dir,
                                     const char *edition_key,
                                     char *out_version,
                                     size_t out_cap)
{
    if (out_version && out_cap > 0)
        out_version[0] = '\0';
    if (!install_dir || !install_dir[0] || !out_version || out_cap == 0)
        return false;
    const char *effective_edition = NULL;
    if (desc && desc->editions && desc->edition_count > 0 && edition_key && edition_key[0])
        effective_edition = edition_key;
    return shimmy_read_version_file(install_dir, effective_edition, out_version, out_cap);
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
