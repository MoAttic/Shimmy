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

static bool identifier_is_numeric(const char *s, size_t len)
{
    if (len == 0)
        return false;
    for (size_t i = 0; i < len; ++i) {
        if (!isdigit((unsigned char)s[i]))
            return false;
    }
    return true;
}

/* Compares two dot-separated identifiers following SemVer 2.0 section 11. */
static int compare_identifier(const char *a, size_t alen, const char *b, size_t blen)
{
    bool a_num = identifier_is_numeric(a, alen);
    bool b_num = identifier_is_numeric(b, blen);
    if (a_num && b_num) {
        while (alen > 1 && *a == '0') {
            ++a;
            --alen;
        }
        while (blen > 1 && *b == '0') {
            ++b;
            --blen;
        }
        if (alen != blen)
            return alen < blen ? -1 : 1;
        int c = memcmp(a, b, alen);
        return c < 0 ? -1 : (c > 0 ? 1 : 0);
    }
    if (a_num != b_num)
        return a_num ? -1 : 1;
    size_t n = alen < blen ? alen : blen;
    int c = memcmp(a, b, n);
    if (c != 0)
        return c < 0 ? -1 : 1;
    if (alen != blen)
        return alen < blen ? -1 : 1;
    return 0;
}

static int compare_prerelease(const char *a, const char *b)
{
    for (;;) {
        const char *a_end = strchr(a, '.');
        const char *b_end = strchr(b, '.');
        size_t alen = a_end ? (size_t)(a_end - a) : strlen(a);
        size_t blen = b_end ? (size_t)(b_end - b) : strlen(b);
        int c = compare_identifier(a, alen, b, blen);
        if (c != 0)
            return c;
        if (!a_end && !b_end)
            return 0;
        if (!a_end)
            return -1;
        if (!b_end)
            return 1;
        a = a_end + 1;
        b = b_end + 1;
    }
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
        int c = compare_prerelease(a->prerelease, b->prerelease);
        if (c != 0)
            return c;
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

const char *shimmy_display_title(const ShimmyGameDescriptor *desc)
{
    if (desc && desc->title && desc->title[0])
        return desc->title;
    return "Game";
}

const char *shimmy_support_url(const ShimmyGameDescriptor *desc)
{
    if (desc && desc->support_url && desc->support_url[0])
        return desc->support_url;
    return SHIMMY_DEFAULT_SUPPORT_URL;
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
