/* SPDX-License-Identifier: MIT */
#include "shimmy/shimmy.h"
#include "shimmy/desktop.h"

#include <ctype.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/** Buffer sizes and the base of version numbers. */
enum { PRERELEASE_BYTES = 64, VERSION_BYTES = 128, DECIMAL = 10 };

/** The parts of one version string. */
typedef struct {
    uint64_t major;
    uint64_t minor;
    uint64_t patch;
    uint64_t commits;
    bool has_prerelease;
    char prerelease[PRERELEASE_BYTES];
    bool valid;
} ParsedVersion;

/** Copies src without the space around it. */
static void trim_copy(const char *src, char *dst, size_t dst_cap)
{
    if (!dst || dst_cap == 0) {
        return;
    }
    dst[0] = '\0';
    if (!src) {
        return;
    }
    while (*src && isspace((unsigned char)*src)) {
        ++src;
    }
    size_t len = strlen(src);
    while (len > 0 && isspace((unsigned char)src[len - 1])) {
        --len;
    }
    if (len >= dst_cap) {
        len = dst_cap - 1;
    }
    memcpy(dst, src, len);
    dst[len] = '\0';
}

/** Reads a decimal number. False without a digit or when it does not fit. */
static bool parse_number(const char **p, uint64_t *out)
{
    if (!isdigit((unsigned char)**p)) {
        return false;
    }
    uint64_t v = 0;
    while (isdigit((unsigned char)**p)) {
        unsigned digit = (unsigned)(**p - '0');
        if (v > (UINT64_MAX - digit) / DECIMAL) {
            return false;
        }
        v = v * DECIMAL + digit;
        ++(*p);
    }
    *out = v;
    return true;
}

/** Reads "major.minor" and an optional ".patch". */
static bool parse_core(const char **s, ParsedVersion *pv)
{
    if (!parse_number(s, &pv->major) || **s != '.') {
        return false;
    }
    ++(*s);
    if (!parse_number(s, &pv->minor)) {
        return false;
    }
    if (**s == '.') {
        ++(*s);
        if (!parse_number(s, &pv->patch)) {
            return false;
        }
    }
    return true;
}

/** Reads the prerelease after "-" and the commit count after "+". */
static void parse_suffix(const char *s, ParsedVersion *pv)
{
    if (*s == '-') {
        ++s;
        pv->has_prerelease = true;
        size_t i = 0;
        while (*s && *s != '+' && !isspace((unsigned char)*s)) {
            if (i + 1 < sizeof pv->prerelease) {
                pv->prerelease[i++] = *s;
            }
            ++s;
        }
        pv->prerelease[i] = '\0';
    }
    if (*s == '+') {
        ++s;
        uint64_t commits = 0;
        if (parse_number(&s, &commits)) {
            pv->commits = commits;
        }
    }
}

/** Reads a version string. valid is false when the number part is not one. */
static ParsedVersion parse_version(const char *s)
{
    ParsedVersion pv;
    memset(&pv, 0, sizeof pv);
    if (!s || !s[0]) {
        return pv;
    }
    while (*s && isspace((unsigned char)*s)) {
        ++s;
    }
    if (*s == 'v' || *s == 'V') {
        ++s;
    }
    if (!parse_core(&s, &pv)) {
        return pv;
    }
    parse_suffix(s, &pv);
    pv.valid = true;
    return pv;
}

/** Tells whether an identifier is all digits. */
static bool identifier_is_numeric(const char *s, size_t len)
{
    if (len == 0) {
        return false;
    }
    for (size_t i = 0; i < len; ++i) {
        if (!isdigit((unsigned char)s[i])) {
            return false;
        }
    }
    return true;
}

/** Answers -1, 0 or 1 by the sign of c. */
static int sign_of(int c)
{
    if (c < 0) {
        return -1;
    }
    return c > 0 ? 1 : 0;
}

/** Orders two numbers. */
static int order(uint64_t a, uint64_t b)
{
    if (a == b) {
        return 0;
    }
    return a < b ? -1 : 1;
}

/** Drops the leading zeros of a numeric identifier. */
static const char *strip_zeros(const char *s, size_t *len)
{
    while (*len > 1 && *s == '0') {
        ++s;
        --*len;
    }
    return s;
}

/** Orders two numeric identifiers of any length. */
static int compare_numeric(const char *a, size_t alen, const char *b, size_t blen)
{
    a = strip_zeros(a, &alen);
    b = strip_zeros(b, &blen);
    if (alen != blen) {
        return order(alen, blen);
    }
    return sign_of(memcmp(a, b, alen));
}

/** Compares two dot-separated identifiers following SemVer 2.0 section 11. */
static int compare_identifier(const char *a, size_t alen, const char *b, size_t blen)
{
    bool a_num = identifier_is_numeric(a, alen);
    bool b_num = identifier_is_numeric(b, blen);
    if (a_num && b_num) {
        return compare_numeric(a, alen, b, blen);
    }
    if (a_num != b_num) {
        return a_num ? -1 : 1;
    }
    int c = memcmp(a, b, alen < blen ? alen : blen);
    if (c != 0) {
        return sign_of(c);
    }
    return order(alen, blen);
}

/** Orders two prerelease strings. */
static int compare_prerelease(const char *a, const char *b)
{
    for (;;) {
        const char *a_end = strchr(a, '.');
        const char *b_end = strchr(b, '.');
        size_t alen = a_end ? (size_t)(a_end - a) : strlen(a);
        size_t blen = b_end ? (size_t)(b_end - b) : strlen(b);
        int c = compare_identifier(a, alen, b, blen);
        if (c != 0) {
            return c;
        }
        if (!a_end && !b_end) {
            return 0;
        }
        if (!a_end) {
            return -1;
        }
        if (!b_end) {
            return 1;
        }
        a = a_end + 1;
        b = b_end + 1;
    }
}

/** Orders the number parts. */
static int compare_core(const ParsedVersion *a, const ParsedVersion *b)
{
    int c = order(a->major, b->major);
    if (c == 0) {
        c = order(a->minor, b->minor);
    }
    if (c == 0) {
        c = order(a->patch, b->patch);
    }
    return c;
}

/** Orders two versions: numbers, then prerelease, then commits. */
static int compare_parsed(const ParsedVersion *a, const ParsedVersion *b)
{
    int c = compare_core(a, b);
    if (c != 0) {
        return c;
    }
    if (a->has_prerelease != b->has_prerelease) {
        return a->has_prerelease ? -1 : 1;
    }
    if (a->has_prerelease) {
        c = compare_prerelease(a->prerelease, b->prerelease);
        if (c != 0) {
            return c;
        }
    }
    return order(a->commits, b->commits);
}

ShimmyVersionSummary shimmy_compare_versions(const char *installed, const char *target)
{
    char inst_trim[VERSION_BYTES];
    char targ_trim[VERSION_BYTES];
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

const char *shimmy_display_title(const ShimmyGameDescriptor *desc)
{
    if (desc && desc->title && desc->title[0]) {
        return desc->title;
    }
    return "Game";
}

const char *shimmy_support_url(const ShimmyGameDescriptor *desc)
{
    if (desc && desc->support_url && desc->support_url[0]) {
        return desc->support_url;
    }
    return SHIMMY_DEFAULT_SUPPORT_URL;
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
