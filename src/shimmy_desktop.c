/* SPDX-License-Identifier: MIT */
#include "shimmy/desktop.h"
#include "shimmy_fs.h"
#include "shimmy_format.h"

#include <ctype.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#define COBJMACROS
#include <windows.h>
#include <shlobj.h>
#include <objbase.h>
#include <shobjidl.h>
#else
#include <fcntl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

static void set_err(char *err, size_t err_cap, const char *msg)
{
    if (err && err_cap > 0) {
        shimmy_format_clip(err, err_cap, "%s", msg ? msg : "unknown error");
    }
}

/* Forward slashes, no leading "./" and no doubled or trailing slash. False when out is too small. */
static bool normalize_rel_path(const char *in, char *out, size_t out_cap)
{
    size_t j = 0;
    size_t i = 0;
    while (in[i] == '/' || in[i] == '\\') {
        ++i;
    }
    while (in[i] == '.' && (in[i + 1] == '/' || in[i + 1] == '\\')) {
        i += 2;
    }
    for (; in[i]; ++i) {
        char c = in[i] == '\\' ? '/' : in[i];
        if (c == '/' && j > 0 && out[j - 1] == '/') {
            continue;
        }
        if (j + 1 >= out_cap) {
            return false;
        }
        out[j++] = c;
    }
    while (j > 0 && out[j - 1] == '/') {
        --j;
    }
    out[j] = '\0';
    return true;
}

static int path_char_cmp(char a, char b)
{
#if defined(_WIN32)
    return tolower((unsigned char)a) - tolower((unsigned char)b);
#else
    return (unsigned char)a - (unsigned char)b;
#endif
}

static bool rel_path_matches_entry(const char *norm_rel, const char *norm_entry)
{
    if (!norm_entry[0]) {
        return false;
    }
    size_t i = 0;
    while (norm_entry[i]) {
        if (!norm_rel[i] || path_char_cmp(norm_rel[i], norm_entry[i]) != 0) {
            return false;
        }
        ++i;
    }
    return norm_rel[i] == '\0' || norm_rel[i] == '/';
}

static bool rel_path_is_ancestor_of_entry(const char *norm_rel, const char *norm_entry)
{
    if (!norm_rel[0]) {
        return false;
    }
    size_t i = 0;
    while (norm_rel[i]) {
        if (!norm_entry[i] || path_char_cmp(norm_rel[i], norm_entry[i]) != 0) {
            return false;
        }
        ++i;
    }
    return norm_entry[i] == '/';
}

typedef bool (*PathRelation)(const char *norm_rel, const char *norm_entry);

/* A path too long to compare counts as related, so nothing unchecked is ever removed. */
static bool any_entry_relates(const char *rel_path, const char *const *entries, size_t count, PathRelation relates)
{
    if (!rel_path || !entries || count == 0) {
        return false;
    }
    char norm_rel[1024];
    if (!normalize_rel_path(rel_path, norm_rel, sizeof norm_rel)) {
        return true;
    }
    if (!norm_rel[0]) {
        return false;
    }
    for (size_t i = 0; i < count; ++i) {
        char norm_entry[1024];
        if (entries[i] && (!normalize_rel_path(entries[i], norm_entry, sizeof norm_entry) ||
                           relates(norm_rel, norm_entry))) {
            return true;
        }
    }
    return false;
}

bool shimmy_path_is_preserved(const char *rel_path,
                              const char *const *preserved_paths,
                              size_t preserved_count)
{
    return any_entry_relates(rel_path, preserved_paths, preserved_count, rel_path_matches_entry);
}

bool shimmy_path_holds_preserved(const char *rel_path,
                                 const char *const *preserved_paths,
                                 size_t preserved_count)
{
    return any_entry_relates(rel_path, preserved_paths, preserved_count, rel_path_is_ancestor_of_entry);
}

bool shimmy_read_version_file(const char *install_dir,
                              char *out_version,
                              size_t out_cap)
{
    if (out_version && out_cap > 0) {
        out_version[0] = '\0';
    }
    if (!install_dir || !install_dir[0] || !out_version || out_cap == 0) {
        return false;
    }
    char path[1024];
    if (!shimmy_fs_join(path, sizeof path, install_dir, "version.txt")) {
        return false;
    }
    char buf[256];
    if (shimmy_fs_read_text(path, buf, sizeof buf) < 0) {
        return false;
    }

    char *start = buf;
    while (*start && isspace((unsigned char)*start)) {
        ++start;
    }
    char *end = start + strlen(start);
    while (end > start && isspace((unsigned char)end[-1])) {
        *--end = '\0';
    }
    if (!start[0]) {
        return false;
    }
    return shimmy_fs_copy_path(out_version, out_cap, start);
}

bool shimmy_desktop_mkdir_p(const char *path, char *err, size_t err_cap)
{
    if (!path || !path[0]) {
        set_err(err, err_cap, "empty directory path");
        return false;
    }
    char tmp[1024];
    if (!shimmy_fs_copy_path(tmp, sizeof tmp, path)) {
        set_err(err, err_cap, "directory path too long");
        return false;
    }
    shimmy_fs_strip_seps(tmp);

    size_t start = 0;
#if defined(_WIN32)
    if (isalpha((unsigned char)tmp[0]) && tmp[1] == ':')
        start = 2;
#endif
    for (size_t i = start + 1; tmp[i]; ++i) {
        if (tmp[i] == '/' || tmp[i] == '\\') {
            char saved = tmp[i];
            tmp[i] = '\0';
            if (tmp[0]) {
                shimmy_fs_make_dir(tmp); /* The last call reports a parent that could not be made. */
            }
            tmp[i] = saved;
        }
    }
    int cause = shimmy_fs_make_dir(tmp);
    if (cause != 0) {
        set_err(err, err_cap, strerror(cause));
        return false;
    }
    return true;
}

bool shimmy_write_version_file(const char *install_dir,
                               const char *version,
                               char *err,
                               size_t err_cap)
{
    if (!install_dir || !install_dir[0] || !version || !version[0]) {
        set_err(err, err_cap, "invalid version file parameters");
        return false;
    }
    if (!shimmy_desktop_mkdir_p(install_dir, err, err_cap)) {
        return false;
    }
    char path[1024];
    if (!shimmy_fs_join(path, sizeof path, install_dir, "version.txt")) {
        set_err(err, err_cap, "version.txt path too long");
        return false;
    }
    char line[300];
    int n = snprintf(line, sizeof line, "%s\n", version);
    if (n < 0 || (size_t)n >= sizeof line) {
        set_err(err, err_cap, "version is too long");
        return false;
    }
    return shimmy_fs_write(path, line, (size_t)n, err, err_cap);
}

bool shimmy_desktop_user_data_dir(const char *game_id, char *out_path, size_t out_cap)
{
    if (!game_id || !game_id[0] || !out_path || out_cap == 0) {
        return false;
    }
#if defined(_WIN32)
    char base[1024];
    DWORD len = GetEnvironmentVariableA("LOCALAPPDATA", base, (DWORD)sizeof base);
    if (len == 0 || len >= sizeof base) {
        if (FAILED(SHGetFolderPathA(NULL, CSIDL_LOCAL_APPDATA, NULL, 0, base))) {
            len = GetEnvironmentVariableA("USERPROFILE", base, (DWORD)sizeof base);
            if (len == 0 || len >= sizeof base)
                return false;
            char appdata[1024];
            if (!shimmy_fs_join(appdata, sizeof appdata, base, "AppData\\Local"))
                return false;
            if (!shimmy_fs_copy_path(base, sizeof base, appdata))
                return false;
        }
    }
    shimmy_fs_strip_seps(base);
    return shimmy_fs_join(out_path, out_cap, base, game_id);
#else
    const char *xdg = getenv("XDG_DATA_HOME");
    if (xdg && xdg[0]) {
        return shimmy_fs_join(out_path, out_cap, xdg, game_id);
    }
    const char *home = getenv("HOME");
    if (!home || !home[0]) {
        return false;
    }
    char local_share[1024];
    if (!shimmy_fs_join(local_share, sizeof local_share, home, ".local/share")) {
        return false;
    }
    return shimmy_fs_join(out_path, out_cap, local_share, game_id);
#endif
}

bool shimmy_desktop_default_install_dir(const char *game_id, char *out_path, size_t out_cap)
{
    if (!game_id || !game_id[0] || !out_path || out_cap == 0) {
        return false;
    }
#if defined(_WIN32)
    char base[1024];
    DWORD len = GetEnvironmentVariableA("LOCALAPPDATA", base, (DWORD)sizeof base);
    if (len == 0 || len >= sizeof base) {
        if (FAILED(SHGetFolderPathA(NULL, CSIDL_LOCAL_APPDATA, NULL, 0, base)))
            return false;
    }
    shimmy_fs_strip_seps(base);
    char programs[1024];
    if (!shimmy_fs_join(programs, sizeof programs, base, "Programs"))
        return false;
    return shimmy_fs_join(out_path, out_cap, programs, game_id);
#else
    return shimmy_desktop_user_data_dir(game_id, out_path, out_cap);
#endif
}

bool shimmy_desktop_clean_binary_path(const ShimmyGameDescriptor *desc,
                                      const char *install_dir,
                                      char *out_path,
                                      size_t out_cap)
{
    if (!desc || !install_dir || !install_dir[0] || !out_path || out_cap == 0) {
        return false;
    }
    const char *exe = (desc->executable_name && desc->executable_name[0]) ? desc->executable_name : desc->id;
    if (!exe || !exe[0]) {
        return false;
    }
#if defined(_WIN32)
    char exe_name[256];
    bool named = false;
    size_t len = strlen(exe);
    if (len >= 4 &&
        tolower((unsigned char)exe[len - 4]) == '.' &&
        tolower((unsigned char)exe[len - 3]) == 'e' &&
        tolower((unsigned char)exe[len - 2]) == 'x' &&
        tolower((unsigned char)exe[len - 1]) == 'e') {
        named = shimmy_format(exe_name, sizeof exe_name, "%s", exe);
    } else {
        named = shimmy_format(exe_name, sizeof exe_name, "%s.exe", exe);
    }
    return named && shimmy_fs_join(out_path, out_cap, install_dir, exe_name);
#else
    return shimmy_fs_join(out_path, out_cap, install_dir, exe);
#endif
}

/* The words for a PE machine or an ELF e_machine value. */
static const char *arch_words(uint32_t pe_machine, uint32_t elf_machine)
{
    if (pe_machine == 0x8664u || elf_machine == 62u) {
        return "64-bit";
    }
    if (pe_machine == 0x014Cu || elf_machine == 3u) {
        return "32-bit";
    }
    if (pe_machine == 0xAA64u || elf_machine == 183u) {
        return "ARM64";
    }
    if (pe_machine == 0x01C4u || elf_machine == 40u) {
        return "32-bit ARM";
    }
    return NULL;
}

static uint32_t read_le(const unsigned char *bytes, int count)
{
    uint32_t value = 0;
    for (int i = count; i-- > 0;) {
        value = (value << 8) | bytes[i];
    }
    return value;
}

/* The machine of the PE header at offset at, within the first n bytes of an image. */
static const char *pe_arch(const unsigned char *image, size_t n, uint32_t at)
{
    if (n < (size_t)at + 6 || memcmp(image + at, "PE\0\0", 4) != 0) {
        return NULL;
    }
    return arch_words(read_le(image + at + 4, 2), 0);
}

const char *shimmy_program_arch(const char *path)
{
    unsigned char head[1024];
    long got = shimmy_fs_read_head(path, head, sizeof head);
    if (got < 20) {
        return NULL;
    }
    size_t n = (size_t)got;
    if (memcmp(head, "\177ELF", 4) == 0) {
        return head[5] == 1 ? arch_words(0, read_le(head + 18, 2)) : NULL;
    }
    if (n < 64 || memcmp(head, "MZ", 2) != 0) {
        return NULL;
    }
    uint32_t at = read_le(head + 0x3C, 4);
    if (at >= 0x100000u) {
        return NULL;
    }
    size_t need = (size_t)at + 6;
    if (need <= sizeof head) {
        return pe_arch(head, n, at);
    }
    /* The file calls read from the start only, so a late PE header needs the whole prefix. */
    unsigned char *image = (unsigned char *)malloc(need);
    if (!image) {
        return NULL;
    }
    long whole = shimmy_fs_read_head(path, image, need);
    const char *arch = whole > 0 ? pe_arch(image, (size_t)whole, at) : NULL;
    free(image);
    return arch;
}

const char *shimmy_build_arch(void)
{
#if defined(__x86_64__) || defined(_M_X64)
    return "64-bit";
#elif defined(__i386__) || defined(_M_IX86)
    return "32-bit";
#elif defined(__aarch64__) || defined(_M_ARM64)
    return "ARM64";
#elif defined(__arm__) || defined(_M_ARM)
    return "32-bit ARM";
#else
    return NULL;
#endif
}

/* --- Desktop Entry Exec quoting (freedesktop Desktop Entry Specification, "The Exec key") ---
 *
 * A shortcut target reaches these helpers in one of two forms:
 *
 *  1. A raw filesystem path to one executable, as the installer resolves it. Spaces, apostrophes,
 *     ampersands, parentheses, backslashes and UTF-8 text are literal path characters. Characters
 *     that only make sense as shell syntax or as extra Exec arguments are refused.
 *
 *  2. A Desktop Entry Exec value holding exactly one double quoted argument, written as it appears
 *     after "Exec=" in a .desktop file. The string escape rule (\\ \s \n \t \r) applies first, then
 *     the quoting rule (\" \` \$ \\ inside the quotes), and a literal percent is written as %%.
 *     The unambiguous file form of a quote inside the argument is \\" and of a backslash is \\\\.
 *
 * Both forms decode to one raw path. Anything after the closing quote, any field code, any unescaped
 * quote, backtick or dollar sign, any control character and any empty path is refused. */

#define SHIMMY_EXEC_TEXT_MAX 4096

static bool utf8_is_well_formed(const unsigned char *s)
{
    while (*s) {
        unsigned char c = *s;
        size_t extra;
        unsigned char lo = 0x80, hi = 0xBF;
        if (c < 0x80) {
            ++s;
            continue;
        } else if (c >= 0xC2 && c <= 0xDF) {
            extra = 1;
        } else if (c >= 0xE0 && c <= 0xEF) {
            extra = 2;
            if (c == 0xE0) {
                lo = 0xA0;
            } else if (c == 0xED) {
                hi = 0x9F;
            }
        } else if (c >= 0xF0 && c <= 0xF4) {
            extra = 3;
            if (c == 0xF0) {
                lo = 0x90;
            } else if (c == 0xF4) {
                hi = 0x8F;
            }
        } else {
            return false;
        }
        ++s;
        for (size_t k = 0; k < extra; ++k, ++s) {
            unsigned char lim_lo = k == 0 ? lo : 0x80;
            unsigned char lim_hi = k == 0 ? hi : 0xBF;
            if (*s < lim_lo || *s > lim_hi) {
                return false;
            }
        }
    }
    return true;
}

static bool is_field_code_letter(char c)
{
    return c != '\0' && strchr("fFuUdDnNickvm", c) != NULL;
}

/* Checks a decoded single executable path. from_quoted is true when the path came out of a
 * Desktop Entry quoted argument, where shell and Exec reserved characters were escaped. */
static bool check_exec_path_text(const char *path, bool from_quoted, char *err, size_t err_cap)
{
    if (!path[0]) {
        set_err(err, err_cap, "binary path is empty");
        return false;
    }
    if (!utf8_is_well_formed((const unsigned char *)path)) {
        set_err(err, err_cap, "binary path is not valid UTF-8");
        return false;
    }
    size_t len = strlen(path);
    for (size_t i = 0; i < len; ++i) {
        unsigned char c = (unsigned char)path[i];
        if (c < 0x20 || c == 0x7F) {
            set_err(err, err_cap, "binary path contains control characters");
            return false;
        }
    }
    if (path[0] == ' ' || path[len - 1] == ' ') {
        set_err(err, err_cap, "shortcut Exec must hold exactly one argument with zero flags");
        return false;
    }
    for (size_t i = 0; i < len; ++i) {
        char c = path[i];
        /* Reject embedded command-line flags like " --user-dir" or " -flag". */
        if (c == ' ' && path[i + 1] == '-') {
            set_err(err, err_cap, "shortcut Exec must not include command-line arguments");
            return false;
        }
        if (c == '=') {
            set_err(err, err_cap, "Desktop Entry executable path must not contain '='");
            return false;
        }
        if (from_quoted) {
            continue;
        }
        if (c == '"') {
            set_err(err, err_cap, "binary path contains an unescaped double quote");
            return false;
        }
        if (c == '`' || c == '$' || c == ';' || c == '|' || c == '<' || c == '>') {
            set_err(err, err_cap, "binary path contains unquoted shell metacharacters");
            return false;
        }
        if (c == '%' && is_field_code_letter(path[i + 1])) {
            set_err(err, err_cap, "shortcut Exec must not include field codes");
            return false;
        }
    }
    return true;
}

static bool decode_quoted_exec(const char *exec, char *out, size_t out_cap, char *err, size_t err_cap)
{
    /* Layer 1: Desktop Entry string escapes. Unknown escapes pass through for layer 2. */
    char unescaped[SHIMMY_EXEC_TEXT_MAX];
    size_t n = 0;
    for (size_t i = 0; exec[i]; ++i) {
        char c = exec[i];
        if (c == '\\' && exec[i + 1]) {
            char e = exec[++i];
            char lit;
            switch (e) {
            case '\\': lit = '\\'; break;
            case 's': lit = ' '; break;
            case 'n': lit = '\n'; break;
            case 't': lit = '\t'; break;
            case 'r': lit = '\r'; break;
            default:
                if (n + 2 >= sizeof unescaped) {
                    goto too_long;
                }
                unescaped[n++] = '\\';
                unescaped[n++] = e;
                continue;
            }
            c = lit;
        }
        if (n + 1 >= sizeof unescaped) {
            goto too_long;
        }
        unescaped[n++] = c;
    }
    unescaped[n] = '\0';
    for (size_t i = 0; i < n; ++i) {
        unsigned char c = (unsigned char)unescaped[i];
        if (c < 0x20 || c == 0x7F) {
            set_err(err, err_cap, "shortcut Exec contains control characters");
            return false;
        }
    }

    /* Layer 2: the quoting rule for one double quoted argument. */
    size_t j = 0;
    bool closed = false;
    for (size_t i = 1; i < n; ++i) {
        char c = unescaped[i];
        if (c == '"') {
            if (i + 1 != n) {
                set_err(err, err_cap, "shortcut Exec must hold exactly one argument with zero flags");
                return false;
            }
            closed = true;
            break;
        }
        if (c == '\\') {
            char e = unescaped[i + 1];
            if (e != '"' && e != '`' && e != '$' && e != '\\') {
                set_err(err, err_cap, "shortcut Exec quoted argument has an invalid backslash escape");
                return false;
            }
            c = e;
            ++i;
        } else if (c == '`' || c == '$') {
            set_err(err, err_cap, "shortcut Exec quoted argument has an unescaped backtick or dollar sign");
            return false;
        } else if (c == '%') {
            if (unescaped[i + 1] != '%') {
                set_err(err, err_cap, "shortcut Exec must not include field codes");
                return false;
            }
            ++i;
        }
        if (j + 1 >= out_cap) {
            goto too_long;
        }
        out[j++] = c;
    }
    out[j] = '\0';
    if (!closed) {
        set_err(err, err_cap, "shortcut Exec quoted argument has no closing double quote");
        return false;
    }
    return check_exec_path_text(out, true, err, err_cap);

too_long:
    set_err(err, err_cap, "binary path too long");
    return false;
}

bool shimmy_desktop_exec_to_path(const char *exec_or_path,
                                 char *out_path,
                                 size_t out_cap,
                                 char *err,
                                 size_t err_cap)
{
    if (!out_path || out_cap == 0) {
        set_err(err, err_cap, "invalid output buffer");
        return false;
    }
    out_path[0] = '\0';
    if (!exec_or_path || !exec_or_path[0]) {
        set_err(err, err_cap, "binary path is empty");
        return false;
    }
    bool ok;
    if (exec_or_path[0] == '"') {
        ok = decode_quoted_exec(exec_or_path, out_path, out_cap, err, err_cap);
    } else {
        int wn = shimmy_format_len(out_path, out_cap, "%s", exec_or_path);
        if (wn < 0 || (size_t)wn >= out_cap) {
            set_err(err, err_cap, "binary path too long");
            ok = false;
        } else {
            ok = check_exec_path_text(out_path, false, err, err_cap);
        }
    }
    if (!ok) {
        out_path[0] = '\0';
    }
    return ok;
}

bool shimmy_desktop_validate_clean_exec(const char *exec_or_path, char *err, size_t err_cap)
{
    char path[SHIMMY_EXEC_TEXT_MAX];
    return shimmy_desktop_exec_to_path(exec_or_path, path, sizeof path, err, err_cap);
}

bool shimmy_desktop_format_exec(const char *exec_or_path,
                                char *out,
                                size_t out_cap,
                                char *err,
                                size_t err_cap)
{
    if (!out || out_cap == 0) {
        set_err(err, err_cap, "invalid output buffer");
        return false;
    }
    out[0] = '\0';
    char path[SHIMMY_EXEC_TEXT_MAX];
    if (!shimmy_desktop_exec_to_path(exec_or_path, path, sizeof path, err, err_cap)) {
        return false;
    }

    /* Reserved characters from the spec, plus percent, force the quoted form. */
    bool needs_quotes = strpbrk(path, " \t\n\"'\\><~|&;$*?#()`%") != NULL;
    size_t j = 0;
#define SHIMMY_EXEC_PUT(text)                                   \
    do {                                                        \
        const char *put_ = (text);                              \
        size_t put_len_ = strlen(put_);                         \
        if (j + put_len_ >= out_cap)                            \
            goto too_long;                                      \
        memcpy(out + j, put_, put_len_);                        \
        j += put_len_;                                          \
    } while (0)
    if (!needs_quotes) {
        SHIMMY_EXEC_PUT(path);
    } else {
        SHIMMY_EXEC_PUT("\"");
        for (const char *p = path; *p; ++p) {
            char one[2] = {*p, '\0'};
            switch (*p) {
            case '"': SHIMMY_EXEC_PUT("\\\\\""); break;
            case '`': SHIMMY_EXEC_PUT("\\\\`"); break;
            case '$': SHIMMY_EXEC_PUT("\\\\$"); break;
            case '\\': SHIMMY_EXEC_PUT("\\\\\\\\"); break;
            case '%': SHIMMY_EXEC_PUT("%%"); break;
            default: SHIMMY_EXEC_PUT(one); break;
            }
        }
        SHIMMY_EXEC_PUT("\"");
    }
#undef SHIMMY_EXEC_PUT
    out[j] = '\0';
    return true;

too_long:
    out[0] = '\0';
    set_err(err, err_cap, "formatted Exec value too long");
    return false;
}

/* Appends s at out and answers the new end. */
static char *put_text(char *out, const char *s)
{
    size_t len = strlen(s);
    memcpy(out, s, len + 1);
    return out + len;
}

/* The letter behind the backslash of a spec string escape, or NUL for a character that needs none. */
static char desktop_escape(char c, bool first)
{
    switch (c) {
    case '\\': return '\\';
    case '\n': return 'n';
    case '\t': return 't';
    case '\r': return 'r';
    case ' ': return first ? 's' : '\0';
    default: return '\0';
    }
}

/* Appends one "Key=value" line of a Desktop Entry with the spec string escapes, which at most double
 * the value. Answers the new end. */
static char *put_desktop_line(char *out, const char *key, const char *value)
{
    out = put_text(out, key);
    *out++ = '=';
    for (const char *p = value; *p; ++p) {
        char escape = desktop_escape(*p, p == value);
        if (escape) {
            *out++ = '\\';
        }
        *out++ = escape ? escape : *p;
    }
    *out++ = '\n';
    return out;
}

bool shimmy_desktop_write_linux_desktop_entry(const char *desktop_file_path,
                                              const ShimmyGameDescriptor *desc,
                                              const char *binary_path,
                                              const char *working_dir,
                                              const char *icon_name_or_path,
                                              char *err,
                                              size_t err_cap)
{
    if (!desktop_file_path || !desktop_file_path[0] || !desc || !desc->title) {
        set_err(err, err_cap, "invalid desktop entry parameters");
        return false;
    }
    char exec_value[SHIMMY_EXEC_TEXT_MAX];
    if (!shimmy_desktop_format_exec(binary_path, exec_value, sizeof exec_value, err, err_cap)) {
        return false;
    }

    /* Ensure parent directory exists. */
    char parent[1024];
    if (!shimmy_fs_copy_path(parent, sizeof parent, desktop_file_path)) {
        set_err(err, err_cap, ".desktop path too long");
        return false;
    }
    char *slash = strrchr(parent, '/');
    if (slash && slash != parent) {
        *slash = '\0';
        if (!shimmy_desktop_mkdir_p(parent, err, err_cap)) {
            return false;
        }
    }

    static const char head[] = "[Desktop Entry]\nVersion=1.0\nType=Application\n";
    static const char foot[] = "Terminal=false\nCategories=Game;\n";
    const char *folder = working_dir ? working_dir : "";
    const char *icon = (icon_name_or_path && icon_name_or_path[0]) ? icon_name_or_path : desc->id ? desc->id : "";
    /* Every escaped value at most doubles, and the keys and line ends of four lines fit in 64 bytes. */
    size_t cap = sizeof head + sizeof foot + 64 + strlen(exec_value) +
                 2 * (strlen(desc->title) + strlen(folder) + strlen(icon));
    char *text = (char *)malloc(cap);
    if (!text) {
        set_err(err, err_cap, "out of memory writing the .desktop file");
        return false;
    }
    char *end = put_text(text, head);
    end = put_desktop_line(end, "Name", desc->title);
    /* Exec holds the one executable, already quoted and escaped per the spec where needed. */
    end = put_text(end, "Exec=");
    end = put_text(end, exec_value);
    end = put_text(end, "\n");
    if (folder[0]) {
        end = put_desktop_line(end, "Path", folder);
    }
    if (icon[0]) {
        end = put_desktop_line(end, "Icon", icon);
    }
    end = put_text(end, foot);
    bool ok = shimmy_fs_write_executable(desktop_file_path, text, (size_t)(end - text), err, err_cap);
    free(text);
    return ok;
}

bool shimmy_desktop_write_hicolor_icon(const char *xdg_data_home,
                                       const char *icon_name,
                                       const uint8_t *png_bytes,
                                       size_t png_size,
                                       int size_px,
                                       char *out_path,
                                       size_t out_cap,
                                       char *err,
                                       size_t err_cap)
{
    if (!xdg_data_home || !xdg_data_home[0] || !icon_name || !icon_name[0] ||
        !png_bytes || png_size < 8 || size_px <= 0) {
        set_err(err, err_cap, "invalid hicolor icon parameters");
        return false;
    }
    char dir[1024];
    int dn = snprintf(dir, sizeof dir, "%s/icons/hicolor/%dx%d/apps", xdg_data_home, size_px, size_px);
    if (dn <= 0 || (size_t)dn >= sizeof dir) {
        set_err(err, err_cap, "icon directory path too long");
        return false;
    }
    if (!shimmy_desktop_mkdir_p(dir, err, err_cap)) {
        return false;
    }

    char file_path[1024];
    int fn = shimmy_format_len(file_path, sizeof file_path, "%s/%s.png", dir, icon_name);
    if (fn <= 0 || (size_t)fn >= sizeof file_path) {
        set_err(err, err_cap, "icon file path too long");
        return false;
    }
    if (!shimmy_fs_write(file_path, png_bytes, png_size, err, err_cap)) {
        return false;
    }
    if (out_path && out_cap > 0 && !shimmy_format(out_path, out_cap, "%s", file_path)) {
        set_err(err, err_cap, "icon file path too long");
        return false;
    }
    return true;
}

#if defined(_WIN32)
static bool utf8_to_wide(const char *src, wchar_t *dst, int dst_cap)
{
    if (!src || !dst || dst_cap <= 0)
        return false;
    int n = MultiByteToWideChar(CP_UTF8, 0, src, -1, dst, dst_cap);
    return n > 0;
}

bool shimmy_desktop_write_windows_lnk(const char *lnk_path,
                                      const char *binary_path,
                                      const char *working_dir,
                                      const char *icon_path,
                                      const char *description,
                                      char *err,
                                      size_t err_cap)
{
    if (!lnk_path || !lnk_path[0]) {
        set_err(err, err_cap, "invalid shortcut path");
        return false;
    }
    char raw_binary[SHIMMY_EXEC_TEXT_MAX];
    if (!shimmy_desktop_exec_to_path(binary_path, raw_binary, sizeof raw_binary, err, err_cap))
        return false;
    binary_path = raw_binary;

    wchar_t w_lnk[MAX_PATH];
    wchar_t w_bin[MAX_PATH];
    wchar_t w_dir[MAX_PATH];
    wchar_t w_ico[MAX_PATH];
    wchar_t w_desc[256];

    /* Explorer draws a blank page for a PNG IconLocation or a forward slash path, so a .png
     * falls back to the binary's resource 0 and the chosen path gets backslashes. */
    int icon_index = 0;
    const char *icon_location = shimmy_desktop_windows_icon_location(icon_path, binary_path, &icon_index);
    char icon_backslashed[SHIMMY_EXEC_TEXT_MAX];
    if (!utf8_to_wide(lnk_path, w_lnk, MAX_PATH) || !utf8_to_wide(binary_path, w_bin, MAX_PATH) ||
        !utf8_to_wide(working_dir ? working_dir : "", w_dir, MAX_PATH) ||
        !shimmy_desktop_windows_backslashes(icon_location, icon_backslashed, sizeof icon_backslashed) ||
        !utf8_to_wide(icon_backslashed, w_ico, MAX_PATH) || !utf8_to_wide(description ? description : "", w_desc, 256)) {
        set_err(err, err_cap, "a shortcut path or text is too long or is not UTF-8");
        return false;
    }

    HRESULT hr_init = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    bool should_uninit = (hr_init == S_OK || hr_init == S_FALSE);

    IShellLinkW *link = NULL;
    HRESULT hr = CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER,
                                  &IID_IShellLinkW, (void **)&link);
    if (FAILED(hr) || !link) {
        if (should_uninit)
            CoUninitialize();
        set_err(err, err_cap, "failed to create IShellLinkW");
        return false;
    }

    hr = IShellLinkW_SetPath(link, w_bin);
    if (SUCCEEDED(hr))
        hr = IShellLinkW_SetArguments(link, L"");
    if (SUCCEEDED(hr) && w_dir[0])
        hr = IShellLinkW_SetWorkingDirectory(link, w_dir);
    if (SUCCEEDED(hr))
        hr = IShellLinkW_SetIconLocation(link, w_ico, icon_index);
    if (SUCCEEDED(hr) && w_desc[0])
        hr = IShellLinkW_SetDescription(link, w_desc);

    IPersistFile *pf = NULL;
    if (SUCCEEDED(hr))
        hr = IShellLinkW_QueryInterface(link, &IID_IPersistFile, (void **)&pf);
    bool ok = false;
    if (SUCCEEDED(hr) && pf) {
        ok = SUCCEEDED(IPersistFile_Save(pf, w_lnk, TRUE));
        IPersistFile_Release(pf);
    }
    IShellLinkW_Release(link);
    if (should_uninit)
        CoUninitialize();

    if (!ok) {
        set_err(err, err_cap, "failed to save Windows .lnk shortcut");
        return false;
    }
    return true;
}
#endif

bool shimmy_desktop_shortcut_stem(const char *title, char *out, size_t out_cap)
{
    if (!title || !title[0] || !shimmy_fs_copy_path(out, out_cap, title)) {
        return false;
    }
    for (char *p = out; *p; ++p) {
        if ((unsigned char)*p < 0x20 || strchr("<>:\"/\\|?*", *p)) {
            *p = '-';
        }
    }
    return true;
}

#if defined(_WIN32)
static bool write_known_folder_lnk(int csidl,
                                   const char *lnk_name,
                                   const ShimmyGameDescriptor *desc,
                                   const char *binary_path,
                                   const char *install_dir,
                                   const char *icon_path,
                                   char *err,
                                   size_t err_cap)
{
    char folder[MAX_PATH];
    char lnk_path[1024];
    if (FAILED(SHGetFolderPathA(NULL, csidl, NULL, 0, folder)) ||
        !shimmy_fs_join(lnk_path, sizeof lnk_path, folder, lnk_name)) {
        set_err(err, err_cap, "cannot find the folder for a shortcut");
        return false;
    }
    return shimmy_desktop_write_windows_lnk(lnk_path, binary_path, install_dir, icon_path, desc->title, err, err_cap);
}
#endif

bool shimmy_desktop_register_shortcuts(const ShimmyGameDescriptor *desc,
                                       const char *install_dir,
                                       const char *binary_path,
                                       const char *icon_path,
                                       bool create_desktop_shortcut,
                                       bool create_menu_shortcut,
                                       char *err,
                                       size_t err_cap)
{
    if (!desc || !desc->id || !desc->title) {
        set_err(err, err_cap, "invalid game descriptor");
        return false;
    }
    if (!create_desktop_shortcut && !create_menu_shortcut) {
        return true;
    }
    if (!shimmy_desktop_validate_clean_exec(binary_path, err, err_cap)) {
        return false;
    }

#if defined(_WIN32)
    char stem[250];
    char lnk_name[256];
    if (!shimmy_desktop_shortcut_stem(desc->title, stem, sizeof stem)) {
        set_err(err, err_cap, "the game title cannot name a shortcut");
        return false;
    }
    if (!shimmy_format(lnk_name, sizeof lnk_name, "%s.lnk", stem)) {
        set_err(err, err_cap, "the game title cannot name a shortcut");
        return false;
    }
    if (create_desktop_shortcut && !write_known_folder_lnk(CSIDL_DESKTOPDIRECTORY, lnk_name, desc, binary_path,
                                                           install_dir, icon_path, err, err_cap))
        return false;
    return !create_menu_shortcut ||
           write_known_folder_lnk(CSIDL_PROGRAMS, lnk_name, desc, binary_path, install_dir, icon_path, err, err_cap);
#else
    char xdg_base[1024];
    const char *xdg = getenv("XDG_DATA_HOME");
    const char *home = getenv("HOME");
    if (xdg && xdg[0]) {
        if (!shimmy_fs_copy_path(xdg_base, sizeof xdg_base, xdg)) {
            set_err(err, err_cap, "XDG_DATA_HOME path too long");
            return false;
        }
        shimmy_fs_strip_seps(xdg_base);
    } else if (home && home[0]) {
        if (!shimmy_fs_join(xdg_base, sizeof xdg_base, home, ".local/share")) {
            set_err(err, err_cap, "XDG_DATA_HOME path too long");
            return false;
        }
    } else {
        set_err(err, err_cap, "cannot resolve HOME or XDG_DATA_HOME");
        return false;
    }

    const char *icon_ref = (icon_path && icon_path[0]) ? icon_path : desc->id;
    if (desc->game_icon_png && desc->game_icon_png_size >= 8 && (!icon_path || !icon_path[0])) {
        char written_icon[1024];
        if (!shimmy_desktop_write_hicolor_icon(xdg_base, desc->id, desc->game_icon_png, desc->game_icon_png_size,
                                               256, written_icon, sizeof written_icon, err, err_cap)) {
            return false;
        }
    }

    char desktop_file[1024];
    if (create_menu_shortcut) {
        int n = shimmy_format_len(desktop_file, sizeof desktop_file, "%s/applications/%s.desktop", xdg_base, desc->id);
        if (n <= 0 || (size_t)n >= sizeof desktop_file) {
            set_err(err, err_cap, "application menu shortcut path too long");
            return false;
        }
        if (!shimmy_desktop_write_linux_desktop_entry(desktop_file, desc, binary_path,
                                                      install_dir, icon_ref, err, err_cap)) {
            return false;
        }
    }
    /* A session without a Desktop folder shows no desktop icons, so there is none to make. */
    char desktop_dir[1024];
    if (create_desktop_shortcut && home && home[0]) {
        char leaf[300];
        int n = snprintf(leaf, sizeof leaf, "%s.desktop", desc->id);
        if (n <= 0 || (size_t)n >= sizeof leaf || !shimmy_fs_join(desktop_dir, sizeof desktop_dir, home, "Desktop") ||
            !shimmy_fs_join(desktop_file, sizeof desktop_file, desktop_dir, leaf)) {
            set_err(err, err_cap, "desktop shortcut path too long");
            return false;
        }
        if (shimmy_fs_is_dir(desktop_dir) &&
            !shimmy_desktop_write_linux_desktop_entry(desktop_file, desc, binary_path, install_dir, icon_ref, err,
                                                      err_cap)) {
            return false;
        }
    }
    return true;
#endif
}

#if !defined(_WIN32)
/* Runs in the forked child: tells the parent why the start failed and ends. */
static void launch_failed(int report_fd)
{
    int cause = errno;
    ssize_t sent = write(report_fd, &cause, sizeof cause);
    _exit(sent == (ssize_t)sizeof cause ? 127 : 126);
}
#endif

bool shimmy_desktop_launch_binary(const char *binary_path,
                                  const char *working_dir,
                                  char *err,
                                  size_t err_cap)
{
    char raw_binary[SHIMMY_EXEC_TEXT_MAX];
    if (!shimmy_desktop_exec_to_path(binary_path, raw_binary, sizeof raw_binary, err, err_cap)) {
        return false;
    }
    binary_path = raw_binary;
#if defined(_WIN32)
    wchar_t w_bin[MAX_PATH];
    wchar_t w_dir[MAX_PATH];
    if (!utf8_to_wide(binary_path, w_bin, MAX_PATH)) {
        set_err(err, err_cap, "UTF-8 conversion failed");
        return false;
    }
    const wchar_t *dir_ptr = NULL;
    if (working_dir && working_dir[0]) {
        if (!utf8_to_wide(working_dir, w_dir, MAX_PATH)) {
            set_err(err, err_cap, "the working folder path is too long or is not UTF-8");
            return false;
        }
        dir_ptr = w_dir;
    }

    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof si);
    memset(&pi, 0, sizeof pi);
    si.cb = sizeof si;
    if (!CreateProcessW(w_bin, NULL, NULL, NULL, FALSE, 0, NULL, dir_ptr, &si, &pi)) {
        set_err(err, err_cap, "failed to launch game binary");
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
#else
    /* The game is a grandchild, so nobody has to reap it. Its end of the pipe closes on a successful
     * exec, so the parent reads either the cause of a failure or nothing. */
    char program[SHIMMY_EXEC_TEXT_MAX];
    if (!shimmy_format(program, sizeof program, "%s", binary_path)) {
        set_err(err, err_cap, "the game binary path is too long");
        return false;
    }
    int report[2];
    if (pipe(report) != 0) {
        set_err(err, err_cap, strerror(errno));
        return false;
    }
    pid_t pid = -1;
    if (fcntl(report[0], F_SETFD, FD_CLOEXEC) == 0 && fcntl(report[1], F_SETFD, FD_CLOEXEC) == 0) {
        pid = fork();
    }
    if (pid < 0) {
        set_err(err, err_cap, strerror(errno));
        close(report[0]);
        close(report[1]);
        return false;
    }
    if (pid == 0) {
        pid_t game = fork();
        if (game < 0) {
            launch_failed(report[1]);
        }
        if (game > 0) {
            _exit(0);
        }
        if (working_dir && working_dir[0] && chdir(working_dir) != 0) {
            launch_failed(report[1]);
        }
        char *argv[2] = {program, NULL};
        execv(program, argv);
        launch_failed(report[1]);
    }
    close(report[1]);
    int cause = 0;
    ssize_t got;
    do {
        got = read(report[0], &cause, sizeof cause);
    } while (got < 0 && errno == EINTR);
    close(report[0]);
    while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {
    }
    if (got == 0) {
        return true;
    }
    set_err(err, err_cap, got == (ssize_t)sizeof cause ? strerror(cause) : "the game did not start");
    return false;
#endif
}

/* --- Minimal plain C uncompressed RGBA PNG writer (zero external libs) --- */

static uint32_t png_adler32(const uint8_t *data, size_t len)
{
    uint32_t a = 1u;
    uint32_t b = 0u;
    for (size_t i = 0; i < len; ++i) {
        a = (a + data[i]) % 65521u;
        b = (b + a) % 65521u;
    }
    return (b << 16) | a;
}

static void put_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)((v >> 24) & 0xFFu);
    p[1] = (uint8_t)((v >> 16) & 0xFFu);
    p[2] = (uint8_t)((v >> 8) & 0xFFu);
    p[3] = (uint8_t)(v & 0xFFu);
}

/* Appends one PNG chunk (length, type, data, CRC) at dst and answers the bytes written. */
static size_t put_png_chunk(uint8_t *dst, const char type[4], const uint8_t *data, size_t len)
{
    put_be32(dst, (uint32_t)len);
    memcpy(dst + 4, type, 4);
    if (len > 0) {
        memcpy(dst + 8, data, len);
    }

    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < 4 + len; ++i) {
        crc ^= dst[4 + i];
        for (int b = 0; b < 8; ++b) {
            crc = (crc & 1u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
        }
    }
    put_be32(dst + 8 + len, crc ^ 0xFFFFFFFFu);
    return 12 + len;
}

/* Encodes RGBA8888 pixels into a malloc'd PNG the caller frees. */
static uint8_t *encode_rgba_png(const uint8_t *rgba,
                                int width,
                                int height,
                                size_t *out_size,
                                char *err,
                                size_t err_cap)
{
    *out_size = 0;
    /* The bound keeps every size below in 32 bits. */
    if (!rgba || width <= 0 || height <= 0 || width > 16384 || height > 16384) {
        set_err(err, err_cap, "invalid PNG image parameters");
        return NULL;
    }
    size_t row_bytes = (size_t)width * 4u + 1u;
    size_t raw_size = row_bytes * (size_t)height;
    uint8_t *raw = (uint8_t *)malloc(raw_size);
    if (!raw) {
        set_err(err, err_cap, "out of memory encoding PNG");
        return NULL;
    }
    for (int y = 0; y < height; ++y) {
        uint8_t *dst = raw + (size_t)y * row_bytes;
        dst[0] = 0; /* Filter type None */
        memcpy(dst + 1, rgba + (size_t)y * (size_t)width * 4u, (size_t)width * 4u);
    }

    size_t block_count = (raw_size + 65534u) / 65535u;
    if (block_count == 0) {
        block_count = 1;
    }
    size_t zlib_size = 2u + raw_size + block_count * 5u + 4u;
    uint8_t *zbuf = (uint8_t *)malloc(zlib_size);
    if (!zbuf) {
        free(raw);
        set_err(err, err_cap, "out of memory encoding PNG zlib stream");
        return NULL;
    }

    size_t pos = 0;
    zbuf[pos++] = 0x78; /* zlib CMF: deflate 32K window */
    zbuf[pos++] = 0x01; /* zlib FLG: no dict, check bits */

    size_t offset = 0;
    while (offset < raw_size) {
        size_t chunk = raw_size - offset;
        if (chunk > 65535u) {
            chunk = 65535u;
        }
        bool last = (offset + chunk >= raw_size);
        zbuf[pos++] = last ? 0x01 : 0x00;
        uint16_t len16 = (uint16_t)chunk;
        uint16_t nlen16 = (uint16_t)(~len16);
        zbuf[pos++] = (uint8_t)(len16 & 0xFFu);
        zbuf[pos++] = (uint8_t)(((unsigned)len16 >> 8u) & 0xFFu);
        zbuf[pos++] = (uint8_t)(nlen16 & 0xFFu);
        zbuf[pos++] = (uint8_t)(((unsigned)nlen16 >> 8u) & 0xFFu);
        memcpy(zbuf + pos, raw + offset, chunk);
        pos += chunk;
        offset += chunk;
    }
    put_be32(zbuf + pos, png_adler32(raw, raw_size));
    pos += 4;
    free(raw);

    static const uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    uint8_t ihdr[13];
    put_be32(ihdr, (uint32_t)width);
    put_be32(ihdr + 4, (uint32_t)height);
    ihdr[8] = 8;  /* bit depth */
    ihdr[9] = 6;  /* RGBA */
    ihdr[10] = 0; /* compression */
    ihdr[11] = 0; /* filter */
    ihdr[12] = 0; /* interlace */

    size_t png_cap = sizeof sig + (12 + sizeof ihdr) + (12 + pos) + 12;
    uint8_t *png = (uint8_t *)malloc(png_cap);
    if (!png) {
        free(zbuf);
        set_err(err, err_cap, "out of memory encoding PNG");
        return NULL;
    }
    size_t n = 0;
    memcpy(png, sig, sizeof sig);
    n += sizeof sig;
    n += put_png_chunk(png + n, "IHDR", ihdr, sizeof ihdr);
    n += put_png_chunk(png + n, "IDAT", zbuf, pos);
    n += put_png_chunk(png + n, "IEND", NULL, 0);
    free(zbuf);
    *out_size = n;
    return png;
}

bool shimmy_write_rgba_png(const char *path,
                           const uint8_t *rgba,
                           int width,
                           int height,
                           char *err,
                           size_t err_cap)
{
    if (!path) {
        set_err(err, err_cap, "invalid PNG image parameters");
        return false;
    }
    size_t png_size = 0;
    uint8_t *png = encode_rgba_png(rgba, width, height, &png_size, err, err_cap);
    if (!png) {
        return false;
    }
    bool ok = shimmy_fs_write(path, png, png_size, err, err_cap);
    free(png);
    return ok;
}

/* --- Windows .ico holding one PNG image, and the shortcut icon choice --- */

static void put_le16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)(((uint32_t)v >> 8u) & 0xFFu);
}

static void put_le32(uint8_t *p, uint32_t v)
{
    put_le16(p, (uint16_t)(v & 0xFFFFu));
    put_le16(p + 2, (uint16_t)((v >> 16) & 0xFFFFu));
}

static uint32_t get_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

bool shimmy_desktop_path_is_png(const char *path)
{
    if (!path) {
        return false;
    }
    size_t len = strlen(path);
    if (len < 5) {
        return false;
    }
    const char *ext = path + len - 4;
    return ext[0] == '.' && tolower((unsigned char)ext[1]) == 'p' &&
           tolower((unsigned char)ext[2]) == 'n' && tolower((unsigned char)ext[3]) == 'g';
}

const char *shimmy_desktop_windows_icon_location(const char *icon_path,
                                                 const char *binary_path,
                                                 int *out_index)
{
    if (out_index) {
        *out_index = 0;
    }
    if (!icon_path || !icon_path[0] || shimmy_desktop_path_is_png(icon_path)) {
        return binary_path;
    }
    return icon_path;
}

bool shimmy_desktop_windows_backslashes(const char *path, char *out, size_t out_cap)
{
    if (!out || out_cap == 0) {
        return false;
    }
    out[0] = '\0';
    if (!path) {
        return false;
    }
    size_t len = strlen(path);
    if (len >= out_cap) {
        return false;
    }
    for (size_t i = 0; i <= len; ++i) {
        out[i] = path[i] == '/' ? '\\' : path[i];
    }
    return true;
}

bool shimmy_write_png_ico(const char *path,
                          const uint8_t *png_bytes,
                          size_t png_size,
                          char *err,
                          size_t err_cap)
{
    static const uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    if (!path || !path[0] || !png_bytes || png_size < 24 || png_size > 0xFFFFFFFFu - 22u ||
        memcmp(png_bytes, sig, sizeof sig) != 0 || memcmp(png_bytes + 12, "IHDR", 4) != 0) {
        set_err(err, err_cap, "icon image is not a PNG");
        return false;
    }
    uint32_t w = get_be32(png_bytes + 16);
    uint32_t h = get_be32(png_bytes + 20);
    if (w == 0 || h == 0) {
        set_err(err, err_cap, "icon PNG has no pixels");
        return false;
    }

    /* ICONDIR then one ICONDIRENTRY. A side of 256 or more is stored as 0. */
    enum { ICO_HEAD = 22 };
    uint8_t *head = (uint8_t *)malloc(ICO_HEAD + png_size);
    if (!head) {
        set_err(err, err_cap, "out of memory writing the icon");
        return false;
    }
    put_le16(head, 0);
    put_le16(head + 2, 1);
    put_le16(head + 4, 1);
    head[6] = (uint8_t)(w >= 256 ? 0 : w);
    head[7] = (uint8_t)(h >= 256 ? 0 : h);
    head[8] = 0;
    head[9] = 0;
    put_le16(head + 10, 1);
    put_le16(head + 12, 32);
    put_le32(head + 14, (uint32_t)png_size);
    put_le32(head + 18, ICO_HEAD);
    memcpy(head + ICO_HEAD, png_bytes, png_size);
    bool ok = shimmy_fs_write(path, head, ICO_HEAD + png_size, err, err_cap);
    free(head);
    return ok;
}

bool shimmy_desktop_save_shortcut_icon(const char *install_dir,
                                       const char *id,
                                       const uint8_t *png_bytes,
                                       size_t png_size,
                                       bool windows_ico,
                                       char *out_path,
                                       size_t out_cap,
                                       char *err,
                                       size_t err_cap)
{
    if (out_path && out_cap > 0) {
        out_path[0] = '\0';
    }
    if (!install_dir || !install_dir[0] || !out_path || out_cap == 0) {
        set_err(err, err_cap, "invalid shortcut icon parameters");
        return false;
    }
    if (!png_bytes || png_size < 8) {
        set_err(err, err_cap, "no shortcut icon image");
        return false;
    }

    char path[SHIMMY_EXEC_TEXT_MAX];
    int pn = snprintf(path, sizeof path, "%s/%s.%s", install_dir, (id && id[0]) ? id : "icon",
                      windows_ico ? "ico" : "png");
    if (pn < 0 || (size_t)pn >= sizeof path || (size_t)pn >= out_cap) {
        set_err(err, err_cap, "shortcut icon path too long");
        return false;
    }

    bool ok;
    if (windows_ico) {
        ok = shimmy_write_png_ico(path, png_bytes, png_size, err, err_cap);
    } else {
        ok = shimmy_fs_write(path, png_bytes, png_size, err, err_cap);
    }
    if (!ok) {
        return false;
    }
    return shimmy_format(out_path, out_cap, "%s", path);
}

bool shimmy_desktop_save_install_icons(const char *install_dir,
                                       const char *id,
                                       const uint8_t *png_bytes,
                                       size_t png_size,
                                       bool windows_ico,
                                       char *shortcut_path,
                                       size_t shortcut_cap,
                                       char *err,
                                       size_t err_cap)
{
    char png_path[SHIMMY_EXEC_TEXT_MAX];
    if (!shimmy_desktop_save_shortcut_icon(install_dir, id, png_bytes, png_size, false,
                                           png_path, sizeof png_path, err, err_cap)) {
        if (shortcut_path && shortcut_cap > 0) {
            shortcut_path[0] = '\0';
        }
        return false;
    }
    if (!windows_ico) {
        if (!shortcut_path || shortcut_cap == 0 || strlen(png_path) >= shortcut_cap) {
            if (shortcut_path && shortcut_cap > 0) {
                shortcut_path[0] = '\0';
            }
            set_err(err, err_cap, "shortcut icon path too long");
            return false;
        }
        return shimmy_format(shortcut_path, shortcut_cap, "%s", png_path);
    }
    return shimmy_desktop_save_shortcut_icon(install_dir, id, png_bytes, png_size, true,
                                             shortcut_path, shortcut_cap, err, err_cap);
}
