/* SPDX-License-Identifier: MIT */
/* The text matchers of the release standard. */

#include "shimmy_standard_internal.h"

#include <ctype.h>
#include <string.h>

/** Tells whether a character is ASCII white space. */
static bool is_space(char c)
{
    return isspace((unsigned char)c) != 0;
}

/** Steps over white space. */
static const char *skip_space(const char *p)
{
    while (is_space(*p)) {
        ++p;
    }
    return p;
}

bool shimmy_standard_is_word(char c)
{
    return c == '_' || isalnum((unsigned char)c) != 0;
}

/** Tells whether text starts with prefix without regard to ASCII case. */
static bool starts_ci(const char *text, const char *prefix)
{
    while (*prefix) {
        if (tolower((unsigned char)*text) != tolower((unsigned char)*prefix)) {
            return false;
        }
        ++text;
        ++prefix;
    }
    return true;
}

const char *shimmy_standard_find_ci(const char *text, const char *needle)
{
    for (; *text; ++text) {
        if (starts_ci(text, needle)) {
            return text;
        }
    }
    return NULL;
}

bool shimmy_standard_alone(const char *text, const char *p, size_t len)
{
    bool open = p == text || !shimmy_standard_is_word(p[-1]);
    return open && !shimmy_standard_is_word(p[len]);
}

/** Tells whether a character is a quote mark. */
static bool is_quote(char c)
{
    return c == '"' || c == '\'';
}

/** Tells whether only white space and one quote stand between the line start and p. */
static bool opens_line(const char *text, const char *p)
{
    if (p > text && is_quote(p[-1])) {
        --p;
    }
    while (p > text && p[-1] != '\n') {
        --p;
        if (!is_space(*p)) {
            return false;
        }
    }
    return true;
}

/** Steps over one quote when there is one. */
static const char *skip_quote(const char *p)
{
    if (is_quote(*p)) {
        return p + 1;
    }
    return p;
}

/** Tells whether a value of the wanted kind starts after an assignment sign. */
static bool assigns(const char *p, StandardValue value)
{
    p = skip_space(skip_quote(p));
    if (*p != ':' && *p != '=') {
        return false;
    }
    p = skip_space(p + 1);
    switch (value) {
    case STANDARD_VALUE_NUMBER:
        return isdigit((unsigned char)*p) != 0;
    case STANDARD_VALUE_ANY:
        return *p != '\0';
    case STANDARD_VALUE_WORD:
        return shimmy_standard_is_word(*skip_quote(p));
    }
    return false;
}

bool shimmy_standard_has_key(const char *text, const char *key, StandardValue value, bool first_on_line)
{
    size_t len = strlen(key);
    for (const char *p = strstr(text, key); p; p = strstr(p + 1, key)) {
        bool placed = !first_on_line || opens_line(text, p);
        if (placed && assigns(p + len, value)) {
            return true;
        }
    }
    return false;
}

bool shimmy_standard_has_scan(const char *lowered)
{
    static const char tool[] = "yr";
    if (strstr(lowered, "yara-x") || strstr(lowered, "release scan")) {
        return true;
    }
    for (const char *p = strstr(lowered, tool); p; p = strstr(p + 1, tool)) {
        const char *after = p + sizeof tool - 1;
        bool open = p == lowered || !shimmy_standard_is_word(p[-1]);
        if (open && is_space(*after) && starts_ci(skip_space(after), "scan")) {
            return true;
        }
    }
    return false;
}

/** Returns the end of a recursive or forced rm command that starts at p, or null. */
static const char *rm_end(const char *p, const char *end)
{
    if (!starts_ci(p, "rm") || !is_space(p[2])) {
        return NULL;
    }
    p = skip_space(p + 2);
    if (p >= end || *p != '-') {
        return NULL;
    }
    bool destructive = false;
    for (++p; p < end && shimmy_standard_is_word(*p); ++p) {
        int flag = tolower((unsigned char)*p);
        destructive = destructive || flag == 'r' || flag == 'f';
    }
    return destructive ? p : NULL;
}

/** Returns the end of a command that removes files and starts at p, or null. */
static const char *remover_end(const char *p, const char *end)
{
    static const char *const removers[] = {"remove_all", "rmtree", "REMOVE_RECURSE", "RemoveDir", "Remove-Item"};
    for (size_t i = 0; i < sizeof removers / sizeof removers[0]; ++i) {
        if (starts_ci(p, removers[i])) {
            return p + strlen(removers[i]);
        }
    }
    return rm_end(p, end);
}

bool shimmy_standard_destroys_user(const char *line, size_t len)
{
    if (!line) {
        return false;
    }
    const char *end = line + len;
    for (const char *p = line; p < end; ++p) {
        const char *after = remover_end(p, end);
        if (!after) {
            continue;
        }
        const char *user = shimmy_standard_find_ci(after, "user");
        if (user && user < end) {
            return true;
        }
    }
    return false;
}

/** Returns the length of an L1 plus R1 pair that starts at p, or 0. */
static size_t pad_pair(const char *text, const char *p)
{
    bool glued = p > text && shimmy_standard_is_word(p[-1]);
    if (strncmp(p, "L1", 2) != 0 || glued) {
        return 0;
    }
    const char *q = skip_space(p + 2);
    if (*q == '+' || *q == '&') {
        ++q;
    } else if (strncmp(q, "and", strlen("and")) == 0) {
        q += strlen("and");
    } else {
        return 0;
    }
    q = skip_space(q);
    if (strncmp(q, "R1", 2) != 0 || shimmy_standard_is_word(q[2])) {
        return 0;
    }
    return (size_t)(q + 2 - p);
}

/** Returns the length of the word of a list that stands alone at p, or 0. */
static size_t word_of(const char *text, const char *p, const char *const *words, size_t count)
{
    for (size_t i = 0; i < count; ++i) {
        size_t len = strlen(words[i]);
        if (strncmp(p, words[i], len) == 0 && shimmy_standard_alone(text, p, len)) {
            return len;
        }
    }
    return 0;
}

size_t shimmy_standard_hotkey(const char *text, const char *p)
{
    static const char *const keys[] = {"SDLK_F1", "SDL_SCANCODE_F1", "GLFW_KEY_F1", "VK_F1", "KEY_F1", "XK_F1"};
    static const char quoted[] = "\"F1\"";
    size_t len = word_of(text, p, keys, sizeof keys / sizeof keys[0]);
    if (len) {
        return len;
    }
    if (strncmp(p, quoted, sizeof quoted - 1) == 0) {
        return sizeof quoted - 1;
    }
    return pad_pair(text, p);
}

size_t shimmy_standard_legacy_word(const char *text, const char *p)
{
    static const char *const words[] = {"legacy", "fallback", "compat", "compatibility", "deprecated"};
    for (size_t i = 0; i < sizeof words / sizeof words[0]; ++i) {
        size_t len = strlen(words[i]);
        if (starts_ci(p, words[i]) && shimmy_standard_alone(text, p, len)) {
            return len;
        }
    }
    return 0;
}

size_t shimmy_standard_literal(const char *p)
{
    if (*p != '"') {
        return 0;
    }
    for (const char *q = p + 1; *q && *q != '\n'; ++q) {
        if (*q == '"') {
            return (size_t)(q + 1 - p);
        }
        if (*q == '\\') {
            ++q;
            if (*q == '\0' || *q == '\n') {
                return 0;
            }
        }
    }
    return 0;
}

bool shimmy_standard_path_like(const char *body, size_t len)
{
    bool joined = false;
    for (size_t i = 0; i < len; ++i) {
        bool joiner = body[i] != '\0' && strchr("_./-", body[i]) != NULL;
        if (!joiner && !shimmy_standard_is_word(body[i])) {
            return false;
        }
        joined = joined || joiner;
    }
    return joined;
}
