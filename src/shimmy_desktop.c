/* SPDX-License-Identifier: MIT */
#include "shimmy/desktop.h"
#include "shimmy_fs.h"
#include "shimmy_format.h"
#include "host/shimmy_host_env.h"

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
#include "shimmy_posix.h"
#include <unistd.h>
#endif

/** Buffer sizes and the limits of names and texts. */
enum {
    PATH_BYTES = 1024,
    VERSION_TEXT_BYTES = 256,
    VERSION_LINE_BYTES = 300,
    EXEC_TEXT_BYTES = 4096,
    DESKTOP_LEAF_BYTES = 300,
    DESKTOP_KEY_ROOM = 64,
    CONTROL_END = 0x20,
    DELETE_CHAR = 0x7F,
    ICON_SIDE_PX = 256
};

/** The UTF-8 lead bytes and the bounds of the bytes that follow them. */
enum {
    ASCII_END = 0x80,
    TAIL_FIRST = 0x80,
    TAIL_LAST = 0xBF,
    TWO_FIRST = 0xC2,
    TWO_LAST = 0xDF,
    THREE_FIRST = 0xE0,
    THREE_LAST = 0xEF,
    FOUR_FIRST = 0xF0,
    FOUR_LAST = 0xF4,
    SURROGATE_LEAD = 0xED,
    AFTER_THREE_FIRST_MIN = 0xA0,
    AFTER_SURROGATE_MAX = 0x9F,
    AFTER_FOUR_FIRST_MIN = 0x90,
    AFTER_FOUR_LAST_MAX = 0x8F,
    THREE_BYTE_TAIL = 3
};

/** The places in PE and ELF headers and their machine numbers. */
enum {
    PE_AMD64 = 0x8664,
    PE_I386 = 0x014C,
    PE_ARM64 = 0xAA64,
    PE_ARM = 0x01C4,
    ELF_AMD64 = 62,
    ELF_I386 = 3,
    ELF_ARM64 = 183,
    ELF_ARM = 40,
    PE_SIGNATURE_BYTES = 4,
    PE_MACHINE_BYTES = 2,
    PE_NEEDED_BYTES = 6,
    PROGRAM_HEAD_BYTES = 1024,
    PROGRAM_MIN_BYTES = 20,
    ELF_DATA_AT = 5,
    ELF_MACHINE_AT = 18,
    MZ_MIN_BYTES = 64,
    MZ_PE_OFFSET_AT = 0x3C,
    MZ_PE_OFFSET_BYTES = 4,
    PE_OFFSET_MAX = 0x100000
};

/** The layout of a PNG with one stored zlib stream, and of a Windows icon that holds it. */
enum {
    PIXEL_BYTES = 4,
    PNG_SIDE_MAX = 16384,
    PNG_SIGNATURE_BYTES = 8,
    CHUNK_TAG_BYTES = 4,
    CHUNK_LENGTH_BYTES = 4,
    CHUNK_DATA_AT = 8,
    CHUNK_OVERHEAD = 12,
    ZLIB_HEADER_BYTES = 2,
    ZLIB_CMF = 0x78,
    ZLIB_FLG = 0x01,
    ADLER_BYTES = 4,
    STORED_HEADER_BYTES = 5,
    IHDR_BYTES = 13,
    IHDR_HEIGHT_AT = 4,
    IHDR_DEPTH_AT = 8,
    IHDR_COLOR_AT = 9,
    IHDR_COMPRESSION_AT = 10,
    IHDR_FILTER_AT = 11,
    IHDR_INTERLACE_AT = 12,
    IHDR_BIT_DEPTH = 8,
    IHDR_RGBA = 6,
    PNG_MIN_BYTES = 24,
    PNG_TAG_AT = 12,
    PNG_WIDTH_AT = 16,
    PNG_HEIGHT_AT = 20,
    PNG_NAME_MIN = 5,
    ICO_HEAD = 22,
    ICO_TYPE_AT = 2,
    ICO_COUNT_AT = 4,
    ICO_WIDTH_AT = 6,
    ICO_HEIGHT_AT = 7,
    ICO_COLORS_AT = 8,
    ICO_RESERVED_AT = 9,
    ICO_PLANES_AT = 10,
    ICO_BITS_AT = 12,
    ICO_SIZE_AT = 14,
    ICO_OFFSET_AT = 18,
    ICO_BITS = 32,
    ICO_SIDE_WRAP = 256
};

static const uint32_t BYTE_BITS = 8u;
static const uint32_t BYTE_MASK = 0xFFu;
static const uint32_t HALF_BITS = 16u;
static const uint32_t HALF_MASK = 0xFFFFu;
static const uint32_t TOP_BITS = 24u;
static const uint32_t ADLER_MODULUS = 65521u;
static const uint32_t CRC_POLYNOMIAL = 0xEDB88320u;
static const uint32_t CRC_ALL = 0xFFFFFFFFu;
static const size_t STORED_MAX = 65535u;
static const uint8_t PNG_SIGNATURE[PNG_SIGNATURE_BYTES] = {137, 80, 78, 71, 13, 10, 26, 10};
static const char PE_SIGNATURE[] = "PE\0\0";
static const char PATH_TOO_LONG[] = "binary path too long";

/** Where the cause of a failure goes. */
typedef struct {
    char *text;
    size_t cap;
} Err;

/** Copies a cause into the caller's buffer when there is one. */
static void set_err(char *err, size_t err_cap, const char *msg)
{
    if (err && err_cap > 0) {
        shimmy_format_clip(err, err_cap, "%s", msg ? msg : "unknown error");
    }
}

/** Sets the cause and answers false. */
static bool refuse(Err err, const char *msg)
{
    set_err(err.text, err.cap, msg);
    return false;
}

/** Tells whether a string is null or empty. */
static bool empty_text(const char *s)
{
    return !s || !s[0];
}

/** Tells whether an output buffer can take nothing. */
static bool no_room(const char *out, size_t cap)
{
    return !out || cap == 0;
}

/** Tells whether a character separates folders. */
static bool is_sep(char c)
{
    return c == '/' || c == '\\';
}

/** Tells whether a path ends in a lower case suffix, in any letter case. */
static bool has_suffix_ci(const char *path, const char *suffix)
{
    size_t len = strlen(path);
    size_t tail = strlen(suffix);
    if (len < tail) {
        return false;
    }
    for (size_t i = 0; i < tail; ++i) {
        if (tolower((unsigned char)path[len - tail + i]) != suffix[i]) {
            return false;
        }
    }
    return true;
}

/** Forward slashes, no leading "./" and no doubled or trailing slash. False when out is too small. */
static bool normalize_rel_path(const char *in, char *out, size_t out_cap)
{
    size_t j = 0;
    size_t i = 0;
    while (is_sep(in[i])) {
        ++i;
    }
    while (in[i] == '.' && is_sep(in[i + 1])) {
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

/** Orders two path characters the way the file system of the platform does. */
static int path_char_cmp(char a, char b)
{
#if defined(_WIN32)
    return tolower((unsigned char)a) - tolower((unsigned char)b);
#else
    return (unsigned char)a - (unsigned char)b;
#endif
}

/** Tells whether a path is an entry or lies under it. */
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

/** Tells whether a path is a folder that an entry lies under. */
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

/** How a path may relate to one preserved entry. */
typedef bool (*PathRelation)(const char *norm_rel, const char *norm_entry);

/** Tells whether one entry relates to a path. An entry too long to compare counts as related. */
static bool entry_relates(const char *norm_rel, const char *entry, PathRelation relates)
{
    if (!entry) {
        return false;
    }
    char norm_entry[PATH_BYTES];
    if (!normalize_rel_path(entry, norm_entry, sizeof norm_entry)) {
        return true;
    }
    return relates(norm_rel, norm_entry);
}

/** A path too long to compare counts as related, so nothing unchecked is ever removed. */
static bool any_entry_relates(const char *rel_path, const char *const *entries, size_t count, PathRelation relates)
{
    if (!rel_path || !entries || count == 0) {
        return false;
    }
    char norm_rel[PATH_BYTES];
    if (!normalize_rel_path(rel_path, norm_rel, sizeof norm_rel)) {
        return true;
    }
    if (!norm_rel[0]) {
        return false;
    }
    for (size_t i = 0; i < count; ++i) {
        if (entry_relates(norm_rel, entries[i], relates)) {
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

/** Cuts the white space off both ends of a text and returns where it starts. */
static char *trimmed(char *text)
{
    char *start = text;
    while (*start && isspace((unsigned char)*start)) {
        ++start;
    }
    char *end = start + strlen(start);
    while (end > start && isspace((unsigned char)end[-1])) {
        *--end = '\0';
    }
    return start;
}

bool shimmy_read_version_file(const char *install_dir,
                              char *out_version,
                              size_t out_cap)
{
    if (out_version && out_cap > 0) {
        out_version[0] = '\0';
    }
    if (empty_text(install_dir) || no_room(out_version, out_cap)) {
        return false;
    }
    char path[PATH_BYTES];
    if (!shimmy_fs_join(path, sizeof path, install_dir, "version.txt")) {
        return false;
    }
    char buf[VERSION_TEXT_BYTES];
    if (shimmy_fs_read_text(path, buf, sizeof buf) < 0) {
        return false;
    }
    char *start = trimmed(buf);
    if (!start[0]) {
        return false;
    }
    return shimmy_fs_copy_path(out_version, out_cap, start);
}

bool shimmy_desktop_mkdir_p(const char *path, char *err, size_t err_cap)
{
    if (empty_text(path)) {
        set_err(err, err_cap, "empty directory path");
        return false;
    }
    char tmp[PATH_BYTES];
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
        if (is_sep(tmp[i])) {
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
    if (empty_text(install_dir) || empty_text(version)) {
        set_err(err, err_cap, "invalid version file parameters");
        return false;
    }
    if (!shimmy_desktop_mkdir_p(install_dir, err, err_cap)) {
        return false;
    }
    char path[PATH_BYTES];
    if (!shimmy_fs_join(path, sizeof path, install_dir, "version.txt")) {
        set_err(err, err_cap, "version.txt path too long");
        return false;
    }
    char line[VERSION_LINE_BYTES];
    int n = snprintf(line, sizeof line, "%s\n", version);
    if (n < 0 || (size_t)n >= sizeof line) {
        set_err(err, err_cap, "version is too long");
        return false;
    }
    return shimmy_fs_write(path, line, (size_t)n, err, err_cap);
}

#if defined(_WIN32)
/** Reads a variable and tells whether the buffer holds a whole, non empty value. */
static bool env_value(const char *name, char *out, size_t cap)
{
    DWORD len = GetEnvironmentVariableA(name, out, (DWORD)cap);
    return len != 0 && len < cap;
}

/** Builds the local data folder from the user profile. */
static bool profile_data_base(char *base, size_t cap)
{
    if (!env_value("USERPROFILE", base, cap)) {
        return false;
    }
    char appdata[PATH_BYTES];
    if (!shimmy_fs_join(appdata, sizeof appdata, base, "AppData\\Local")) {
        return false;
    }
    return shimmy_fs_copy_path(base, cap, appdata);
}

/** Joins the game folder below the local application data folder. */
static bool platform_data_dir(const char *game_id, char *out_path, size_t out_cap)
{
    char base[PATH_BYTES];
    if (!env_value("LOCALAPPDATA", base, sizeof base) &&
        FAILED(SHGetFolderPathA(NULL, CSIDL_LOCAL_APPDATA, NULL, 0, base)) && !profile_data_base(base, sizeof base)) {
        return false;
    }
    shimmy_fs_strip_seps(base);
    return shimmy_fs_join(out_path, out_cap, base, game_id);
}
#else
/** Joins the game folder below XDG_DATA_HOME, or below .local/share of the home folder. */
static bool platform_data_dir(const char *game_id, char *out_path, size_t out_cap)
{
    const char *xdg = shimmy_host_env("XDG_DATA_HOME");
    if (!empty_text(xdg)) {
        return shimmy_fs_join(out_path, out_cap, xdg, game_id);
    }
    const char *home = shimmy_host_env("HOME");
    if (empty_text(home)) {
        return false;
    }
    char local_share[PATH_BYTES];
    if (!shimmy_fs_join(local_share, sizeof local_share, home, ".local/share")) {
        return false;
    }
    return shimmy_fs_join(out_path, out_cap, local_share, game_id);
}
#endif

bool shimmy_desktop_user_data_dir(const char *game_id, char *out_path, size_t out_cap)
{
    if (empty_text(game_id) || no_room(out_path, out_cap)) {
        return false;
    }
    return platform_data_dir(game_id, out_path, out_cap);
}

bool shimmy_desktop_default_install_dir(const char *game_id, char *out_path, size_t out_cap)
{
    if (empty_text(game_id) || no_room(out_path, out_cap)) {
        return false;
    }
#if defined(_WIN32)
    char base[PATH_BYTES];
    if (!env_value("LOCALAPPDATA", base, sizeof base) &&
        FAILED(SHGetFolderPathA(NULL, CSIDL_LOCAL_APPDATA, NULL, 0, base))) {
        return false;
    }
    shimmy_fs_strip_seps(base);
    char programs[PATH_BYTES];
    if (!shimmy_fs_join(programs, sizeof programs, base, "Programs"))
        return false;
    return shimmy_fs_join(out_path, out_cap, programs, game_id);
#else
    return shimmy_desktop_user_data_dir(game_id, out_path, out_cap);
#endif
}

/** Returns the executable name of a game, or null when it has none. */
static const char *executable_of(const ShimmyGameDescriptor *desc)
{
    const char *exe = desc->id;
    if (!empty_text(desc->executable_name)) {
        exe = desc->executable_name;
    }
    return empty_text(exe) ? NULL : exe;
}

bool shimmy_desktop_clean_binary_path(const ShimmyGameDescriptor *desc,
                                      const char *install_dir,
                                      char *out_path,
                                      size_t out_cap)
{
    if (!desc || empty_text(install_dir) || no_room(out_path, out_cap)) {
        return false;
    }
    const char *exe = executable_of(desc);
    if (!exe) {
        return false;
    }
#if defined(_WIN32)
    char exe_name[VERSION_TEXT_BYTES];
    const char *suffix = has_suffix_ci(exe, ".exe") ? "" : ".exe";
    bool named = shimmy_format(exe_name, sizeof exe_name, "%s%s", exe, suffix);
    return named && shimmy_fs_join(out_path, out_cap, install_dir, exe_name);
#else
    return shimmy_fs_join(out_path, out_cap, install_dir, exe);
#endif
}

/** The words for a PE machine or an ELF e_machine value. */
static const char *arch_words(uint32_t pe_machine, uint32_t elf_machine)
{
    if (pe_machine == PE_AMD64 || elf_machine == ELF_AMD64) {
        return "64-bit";
    }
    if (pe_machine == PE_I386 || elf_machine == ELF_I386) {
        return "32-bit";
    }
    if (pe_machine == PE_ARM64 || elf_machine == ELF_ARM64) {
        return "ARM64";
    }
    if (pe_machine == PE_ARM || elf_machine == ELF_ARM) {
        return "32-bit ARM";
    }
    return NULL;
}

/** Reads a little endian number of count bytes. */
static uint32_t read_le(const unsigned char *bytes, int count)
{
    uint32_t value = 0;
    for (int i = count; i-- > 0;) {
        value = (value << BYTE_BITS) | bytes[i];
    }
    return value;
}

/** The machine of the PE header at offset at, within the first n bytes of an image. */
static const char *pe_arch(const unsigned char *image, size_t n, uint32_t at)
{
    if (n < (size_t)at + PE_NEEDED_BYTES || memcmp(image + at, PE_SIGNATURE, PE_SIGNATURE_BYTES) != 0) {
        return NULL;
    }
    return arch_words(read_le(image + at + PE_SIGNATURE_BYTES, PE_MACHINE_BYTES), 0);
}

/** Reads a PE header that lies past the first bytes of a file. */
static const char *late_pe_arch(const char *path, size_t need, uint32_t at)
{
    /* The file calls read from the start only, so a late PE header needs the whole prefix. */
    unsigned char *image = (unsigned char *)malloc(need);
    if (!image) {
        return NULL;
    }
    int64_t whole = shimmy_fs_read_head(path, image, need);
    const char *arch = whole > 0 ? pe_arch(image, (size_t)whole, at) : NULL;
    free(image);
    return arch;
}

const char *shimmy_program_arch(const char *path)
{
    unsigned char head[PROGRAM_HEAD_BYTES];
    int64_t got = shimmy_fs_read_head(path, head, sizeof head);
    if (got < PROGRAM_MIN_BYTES) {
        return NULL;
    }
    size_t n = (size_t)got;
    if (memcmp(head, "\177ELF", strlen("\177ELF")) == 0) {
        return head[ELF_DATA_AT] == 1 ? arch_words(0, read_le(head + ELF_MACHINE_AT, PE_MACHINE_BYTES)) : NULL;
    }
    if (n < MZ_MIN_BYTES || memcmp(head, "MZ", strlen("MZ")) != 0) {
        return NULL;
    }
    uint32_t at = read_le(head + MZ_PE_OFFSET_AT, MZ_PE_OFFSET_BYTES);
    if (at >= PE_OFFSET_MAX) {
        return NULL;
    }
    size_t need = (size_t)at + PE_NEEDED_BYTES;
    if (need <= sizeof head) {
        return pe_arch(head, n, at);
    }
    return late_pe_arch(path, need, at);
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

/** How many bytes follow a UTF-8 lead byte and what the first of them may be. */
typedef struct {
    size_t extra;
    unsigned char lo;
    unsigned char hi;
} Tail;

/** Narrows the first byte after a lead byte whose range would allow an overlong or surrogate form. */
static void narrow_tail(unsigned char c, Tail *tail)
{
    if (c == THREE_FIRST) {
        tail->lo = AFTER_THREE_FIRST_MIN;
    } else if (c == SURROGATE_LEAD) {
        tail->hi = AFTER_SURROGATE_MAX;
    } else if (c == FOUR_FIRST) {
        tail->lo = AFTER_FOUR_FIRST_MIN;
    } else if (c == FOUR_LAST) {
        tail->hi = AFTER_FOUR_LAST_MAX;
    }
}

/** Reads a lead byte above ASCII, or answers false for a byte that starts no character. */
static bool utf8_lead(unsigned char c, Tail *tail)
{
    if (c >= TWO_FIRST && c <= TWO_LAST) {
        tail->extra = 1;
    } else if (c >= THREE_FIRST && c <= THREE_LAST) {
        tail->extra = 2;
    } else if (c >= FOUR_FIRST && c <= FOUR_LAST) {
        tail->extra = THREE_BYTE_TAIL;
    } else {
        return false;
    }
    narrow_tail(c, tail);
    return true;
}

/** Checks the bytes that follow a lead byte. A NUL is below every bound, so a cut text fails. */
static bool utf8_tail(const unsigned char *s, const Tail *tail)
{
    for (size_t k = 0; k < tail->extra; ++k) {
        unsigned char lim_lo = k == 0 ? tail->lo : TAIL_FIRST;
        unsigned char lim_hi = k == 0 ? tail->hi : TAIL_LAST;
        if (s[k] < lim_lo || s[k] > lim_hi) {
            return false;
        }
    }
    return true;
}

/** Tells whether a text is valid UTF-8. */
static bool utf8_is_well_formed(const unsigned char *s)
{
    while (*s) {
        unsigned char c = *s++;
        if (c < ASCII_END) {
            continue;
        }
        Tail tail = {0, TAIL_FIRST, TAIL_LAST};
        if (!utf8_lead(c, &tail) || !utf8_tail(s, &tail)) {
            return false;
        }
        s += tail.extra;
    }
    return true;
}

/** Tells whether a letter after a percent sign makes an Exec field code. */
static bool is_field_code_letter(char c)
{
    return c != '\0' && strchr("fFuUdDnNickvm", c) != NULL;
}

/** Tells whether a text holds a control character. */
static bool has_control(const char *text)
{
    for (; *text; ++text) {
        unsigned char c = (unsigned char)*text;
        if (c < CONTROL_END || c == DELETE_CHAR) {
            return true;
        }
    }
    return false;
}

/** Returns why the character at i may not stand in a shortcut path, or null. */
static const char *refused_char(const char *path, size_t i, bool from_quoted)
{
    char c = path[i];
    /* Reject embedded command-line flags like " --user-dir" or " -flag". */
    if (c == ' ' && path[i + 1] == '-') {
        return "shortcut Exec must not include command-line arguments";
    }
    if (c == '=') {
        return "Desktop Entry executable path must not contain '='";
    }
    if (from_quoted) {
        return NULL;
    }
    if (c == '"') {
        return "binary path contains an unescaped double quote";
    }
    if (strchr("`$;|<>", c)) {
        return "binary path contains unquoted shell metacharacters";
    }
    if (c == '%' && is_field_code_letter(path[i + 1])) {
        return "shortcut Exec must not include field codes";
    }
    return NULL;
}

/** Checks a decoded single executable path. from_quoted is true when the path came out of a
 * Desktop Entry quoted argument, where shell and Exec reserved characters were escaped. */
static bool check_exec_path_text(const char *path, bool from_quoted, char *err, size_t err_cap)
{
    Err why = {err, err_cap};
    if (!path[0]) {
        return refuse(why, "binary path is empty");
    }
    if (!utf8_is_well_formed((const unsigned char *)path)) {
        return refuse(why, "binary path is not valid UTF-8");
    }
    if (has_control(path)) {
        return refuse(why, "binary path contains control characters");
    }
    size_t len = strlen(path);
    if (path[0] == ' ' || path[len - 1] == ' ') {
        return refuse(why, "shortcut Exec must hold exactly one argument with zero flags");
    }
    for (size_t i = 0; i < len; ++i) {
        const char *cause = refused_char(path, i, from_quoted);
        if (cause) {
            return refuse(why, cause);
        }
    }
    return true;
}

/** Reads the letter of a Desktop Entry string escape. */
static bool string_escape(char letter, char *out)
{
    switch (letter) {
    case '\\': *out = '\\'; break;
    case 's': *out = ' '; break;
    case 'n': *out = '\n'; break;
    case 't': *out = '\t'; break;
    case 'r': *out = '\r'; break;
    default: return false;
    }
    return true;
}

/** Layer 1: Desktop Entry string escapes. Unknown escapes pass through for layer 2. False when the
 * result does not fit. */
static bool unescape_entry(const char *exec, char *out, size_t cap, size_t *len)
{
    size_t n = 0;
    for (size_t i = 0; exec[i]; ++i) {
        char c = exec[i];
        if (c == '\\' && exec[i + 1]) {
            char letter = exec[++i];
            if (!string_escape(letter, &c)) {
                if (n + 2 >= cap) {
                    return false;
                }
                out[n++] = '\\';
                out[n++] = letter;
                continue;
            }
        }
        if (n + 1 >= cap) {
            return false;
        }
        out[n++] = c;
    }
    out[n] = '\0';
    *len = n;
    return true;
}

/** Reads one character inside the quotes and returns why it is refused, or null. */
static const char *quoted_char(const char *text, size_t *i, char *out)
{
    char c = text[*i];
    if (c == '\\') {
        char next = text[*i + 1];
        if (next == '\0' || !strchr("\"`$\\", next)) {
            return "shortcut Exec quoted argument has an invalid backslash escape";
        }
        c = next;
        ++*i;
    } else if (c == '`' || c == '$') {
        return "shortcut Exec quoted argument has an unescaped backtick or dollar sign";
    } else if (c == '%') {
        if (text[*i + 1] != '%') {
            return "shortcut Exec must not include field codes";
        }
        ++*i;
    }
    *out = c;
    return NULL;
}

/** Layer 2: the quoting rule for one double quoted argument. */
static bool unquote(const char *text, size_t n, char *out, size_t out_cap, Err err)
{
    size_t j = 0;
    bool closed = false;
    for (size_t i = 1; i < n; ++i) {
        if (text[i] == '"') {
            if (i + 1 != n) {
                return refuse(err, "shortcut Exec must hold exactly one argument with zero flags");
            }
            closed = true;
            break;
        }
        char c = '\0';
        const char *cause = quoted_char(text, &i, &c);
        if (cause) {
            return refuse(err, cause);
        }
        if (j + 1 >= out_cap) {
            return refuse(err, PATH_TOO_LONG);
        }
        out[j++] = c;
    }
    out[j] = '\0';
    if (!closed) {
        return refuse(err, "shortcut Exec quoted argument has no closing double quote");
    }
    return true;
}

/** Decodes a Desktop Entry Exec value of one quoted argument into its raw path. */
static bool decode_quoted_exec(const char *exec, char *out, size_t out_cap, char *err, size_t err_cap)
{
    Err why = {err, err_cap};
    char unescaped[EXEC_TEXT_BYTES];
    size_t n = 0;
    if (!unescape_entry(exec, unescaped, sizeof unescaped, &n)) {
        return refuse(why, PATH_TOO_LONG);
    }
    if (has_control(unescaped)) {
        return refuse(why, "shortcut Exec contains control characters");
    }
    if (!unquote(unescaped, n, out, out_cap, why)) {
        return false;
    }
    return check_exec_path_text(out, true, err, err_cap);
}

bool shimmy_desktop_exec_to_path(const char *exec_or_path,
                                 char *out_path,
                                 size_t out_cap,
                                 char *err,
                                 size_t err_cap)
{
    if (no_room(out_path, out_cap)) {
        set_err(err, err_cap, "invalid output buffer");
        return false;
    }
    out_path[0] = '\0';
    if (empty_text(exec_or_path)) {
        set_err(err, err_cap, "binary path is empty");
        return false;
    }
    bool ok;
    if (exec_or_path[0] == '"') {
        ok = decode_quoted_exec(exec_or_path, out_path, out_cap, err, err_cap);
    } else {
        int wn = shimmy_format_len(out_path, out_cap, "%s", exec_or_path);
        if (wn < 0 || (size_t)wn >= out_cap) {
            set_err(err, err_cap, PATH_TOO_LONG);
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
    char path[EXEC_TEXT_BYTES];
    return shimmy_desktop_exec_to_path(exec_or_path, path, sizeof path, err, err_cap);
}

/** A text being written into a fixed buffer, and whether it still fits. */
typedef struct {
    char *out;
    size_t cap;
    size_t len;
    bool full;
} Fixed;

/** Appends text while it fits with its NUL. */
static void fixed_put(Fixed *f, const char *text)
{
    size_t len = strlen(text);
    if (f->full || f->len + len >= f->cap) {
        f->full = true;
        return;
    }
    memcpy(f->out + f->len, text, len);
    f->len += len;
}

/** Appends one path character in the unambiguous file form of a quoted argument. */
static void fixed_put_quoted(Fixed *f, char c)
{
    char one[2] = {c, '\0'};
    switch (c) {
    case '"': fixed_put(f, "\\\\\""); break;
    case '`': fixed_put(f, "\\\\`"); break;
    case '$': fixed_put(f, "\\\\$"); break;
    case '\\': fixed_put(f, "\\\\\\\\"); break;
    case '%': fixed_put(f, "%%"); break;
    default: fixed_put(f, one); break;
    }
}

bool shimmy_desktop_format_exec(const char *exec_or_path,
                                char *out,
                                size_t out_cap,
                                char *err,
                                size_t err_cap)
{
    if (no_room(out, out_cap)) {
        set_err(err, err_cap, "invalid output buffer");
        return false;
    }
    out[0] = '\0';
    char path[EXEC_TEXT_BYTES];
    if (!shimmy_desktop_exec_to_path(exec_or_path, path, sizeof path, err, err_cap)) {
        return false;
    }

    /* Reserved characters from the spec, plus percent, force the quoted form. */
    bool needs_quotes = strpbrk(path, " \t\n\"'\\><~|&;$*?#()`%") != NULL;
    Fixed value = {out, out_cap, 0, false};
    if (!needs_quotes) {
        fixed_put(&value, path);
    } else {
        fixed_put(&value, "\"");
        for (const char *p = path; *p; ++p) {
            fixed_put_quoted(&value, *p);
        }
        fixed_put(&value, "\"");
    }
    if (value.full) {
        out[0] = '\0';
        set_err(err, err_cap, "formatted Exec value too long");
        return false;
    }
    out[value.len] = '\0';
    return true;
}

/** Appends s at out and answers the new end. */
static char *put_text(char *out, const char *s)
{
    size_t len = strlen(s);
    memcpy(out, s, len + 1);
    return out + len;
}

/** The letter behind the backslash of a spec string escape, or NUL for a character that needs none. */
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

/** Appends one "Key=value" line of a Desktop Entry with the spec string escapes, which at most double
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

/** The values of one Desktop Entry. */
typedef struct {
    const char *title;
    const char *exec; /* Already quoted and escaped per the spec. */
    const char *folder;
    const char *icon;
} Entry;

/** Renders a Desktop Entry into memory the caller frees, or answers null when memory runs out. */
static char *entry_text(const Entry *entry, size_t *len)
{
    static const char head[] = "[Desktop Entry]\nVersion=1.0\nType=Application\n";
    static const char foot[] = "Terminal=false\nCategories=Game;\n";
    /* Every escaped value at most doubles, and the keys and line ends of four lines fit in the room. */
    size_t cap = sizeof head + sizeof foot + DESKTOP_KEY_ROOM + strlen(entry->exec) +
                 2 * (strlen(entry->title) + strlen(entry->folder) + strlen(entry->icon));
    char *text = (char *)malloc(cap);
    if (!text) {
        return NULL;
    }
    char *end = put_text(text, head);
    end = put_desktop_line(end, "Name", entry->title);
    /* Exec holds the one executable, already quoted and escaped per the spec where needed. */
    end = put_text(end, "Exec=");
    end = put_text(end, entry->exec);
    end = put_text(end, "\n");
    if (entry->folder[0]) {
        end = put_desktop_line(end, "Path", entry->folder);
    }
    if (entry->icon[0]) {
        end = put_desktop_line(end, "Icon", entry->icon);
    }
    end = put_text(end, foot);
    *len = (size_t)(end - text);
    return text;
}

/** Makes the folder a file goes into. */
static bool make_parent(const char *file_path, char *err, size_t err_cap)
{
    char parent[PATH_BYTES];
    if (!shimmy_fs_copy_path(parent, sizeof parent, file_path)) {
        set_err(err, err_cap, ".desktop path too long");
        return false;
    }
    char *slash = strrchr(parent, '/');
    if (slash && slash != parent) {
        *slash = '\0';
        return shimmy_desktop_mkdir_p(parent, err, err_cap);
    }
    return true;
}

bool shimmy_desktop_write_linux_desktop_entry(const char *desktop_file_path,
                                              const ShimmyGameDescriptor *desc,
                                              const char *binary_path,
                                              const char *working_dir,
                                              const char *icon_name_or_path,
                                              char *err,
                                              size_t err_cap)
{
    if (empty_text(desktop_file_path) || !desc || !desc->title) {
        set_err(err, err_cap, "invalid desktop entry parameters");
        return false;
    }
    char exec_value[EXEC_TEXT_BYTES];
    if (!shimmy_desktop_format_exec(binary_path, exec_value, sizeof exec_value, err, err_cap)) {
        return false;
    }
    if (!make_parent(desktop_file_path, err, err_cap)) {
        return false;
    }

    Entry entry = {desc->title, exec_value, "", ""};
    if (working_dir) {
        entry.folder = working_dir;
    }
    if (desc->id) {
        entry.icon = desc->id;
    }
    if (!empty_text(icon_name_or_path)) {
        entry.icon = icon_name_or_path;
    }
    size_t len = 0;
    char *text = entry_text(&entry, &len);
    if (!text) {
        set_err(err, err_cap, "out of memory writing the .desktop file");
        return false;
    }
    bool ok = shimmy_fs_write_executable(desktop_file_path, text, len, err, err_cap);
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
    bool unnamed = empty_text(xdg_data_home) || empty_text(icon_name);
    bool no_image = !png_bytes || png_size < PNG_SIGNATURE_BYTES || size_px <= 0;
    if (unnamed || no_image) {
        set_err(err, err_cap, "invalid hicolor icon parameters");
        return false;
    }
    char dir[PATH_BYTES];
    int dn = snprintf(dir, sizeof dir, "%s/icons/hicolor/%dx%d/apps", xdg_data_home, size_px, size_px);
    if (dn <= 0 || (size_t)dn >= sizeof dir) {
        set_err(err, err_cap, "icon directory path too long");
        return false;
    }
    if (!shimmy_desktop_mkdir_p(dir, err, err_cap)) {
        return false;
    }

    char file_path[PATH_BYTES];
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
/** Room for the description of a shortcut in wide characters. */
enum { LNK_DESCRIPTION_CHARS = 256 };

/** Converts UTF-8 into a wide buffer. */
static bool utf8_to_wide(const char *src, wchar_t *dst, int dst_cap)
{
    if (!src || !dst || dst_cap <= 0)
        return false;
    int n = MultiByteToWideChar(CP_UTF8, 0, src, -1, dst, dst_cap);
    return n > 0;
}

/** The texts of one shortcut as the caller gave them. */
typedef struct {
    const char *lnk_path;
    const char *binary_path;
    const char *working_dir;
    const char *icon_path;
    const char *description;
} LnkSource;

/** The same texts in wide characters, ready for the shell. */
typedef struct {
    wchar_t lnk[MAX_PATH];
    wchar_t bin[MAX_PATH];
    wchar_t dir[MAX_PATH];
    wchar_t ico[MAX_PATH];
    wchar_t desc[LNK_DESCRIPTION_CHARS];
    int icon_index;
} LnkWide;

/** Widens every text of a shortcut. */
static bool widen_link(const LnkSource *s, LnkWide *w)
{
    /* Explorer draws a blank page for a PNG IconLocation or a forward slash path, so a .png
     * falls back to the binary's resource 0 and the chosen path gets backslashes. */
    w->icon_index = 0;
    const char *icon_location = shimmy_desktop_windows_icon_location(s->icon_path, s->binary_path, &w->icon_index);
    char icon_backslashed[EXEC_TEXT_BYTES];
    if (!utf8_to_wide(s->lnk_path, w->lnk, MAX_PATH) || !utf8_to_wide(s->binary_path, w->bin, MAX_PATH)) {
        return false;
    }
    if (!utf8_to_wide(s->working_dir ? s->working_dir : "", w->dir, MAX_PATH)) {
        return false;
    }
    if (!shimmy_desktop_windows_backslashes(icon_location, icon_backslashed, sizeof icon_backslashed) ||
        !utf8_to_wide(icon_backslashed, w->ico, MAX_PATH)) {
        return false;
    }
    return utf8_to_wide(s->description ? s->description : "", w->desc, LNK_DESCRIPTION_CHARS);
}

/** Puts the target, folder, icon and description on a shell link. */
static HRESULT fill_link(IShellLinkW *link, const LnkWide *w)
{
    HRESULT hr = IShellLinkW_SetPath(link, w->bin);
    if (SUCCEEDED(hr))
        hr = IShellLinkW_SetArguments(link, L"");
    if (SUCCEEDED(hr) && w->dir[0])
        hr = IShellLinkW_SetWorkingDirectory(link, w->dir);
    if (SUCCEEDED(hr))
        hr = IShellLinkW_SetIconLocation(link, w->ico, w->icon_index);
    if (SUCCEEDED(hr) && w->desc[0])
        hr = IShellLinkW_SetDescription(link, w->desc);
    return hr;
}

/** Saves a shell link to its .lnk file. */
static bool persist_link(IShellLinkW *link, const wchar_t *path)
{
    IPersistFile *pf = NULL;
    HRESULT hr = IShellLinkW_QueryInterface(link, &IID_IPersistFile, (void **)&pf);
    bool ok = false;
    if (SUCCEEDED(hr) && pf) {
        ok = SUCCEEDED(IPersistFile_Save(pf, path, TRUE));
        IPersistFile_Release(pf);
    }
    return ok;
}

/** Creates the shortcut file and returns why it could not, or null. */
static const char *create_lnk(const LnkWide *w)
{
    HRESULT hr_init = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    bool should_uninit = (hr_init == S_OK || hr_init == S_FALSE);

    IShellLinkW *link = NULL;
    HRESULT hr = CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER,
                                  &IID_IShellLinkW, (void **)&link);
    if (FAILED(hr) || !link) {
        if (should_uninit)
            CoUninitialize();
        return "failed to create IShellLinkW";
    }
    bool ok = SUCCEEDED(fill_link(link, w)) && persist_link(link, w->lnk);
    IShellLinkW_Release(link);
    if (should_uninit)
        CoUninitialize();
    return ok ? NULL : "failed to save Windows .lnk shortcut";
}

bool shimmy_desktop_write_windows_lnk(const char *lnk_path,
                                      const char *binary_path,
                                      const char *working_dir,
                                      const char *icon_path,
                                      const char *description,
                                      char *err,
                                      size_t err_cap)
{
    if (empty_text(lnk_path)) {
        set_err(err, err_cap, "invalid shortcut path");
        return false;
    }
    char raw_binary[EXEC_TEXT_BYTES];
    if (!shimmy_desktop_exec_to_path(binary_path, raw_binary, sizeof raw_binary, err, err_cap))
        return false;

    LnkSource source = {lnk_path, raw_binary, working_dir, icon_path, description};
    LnkWide wide;
    if (!widen_link(&source, &wide)) {
        set_err(err, err_cap, "a shortcut path or text is too long or is not UTF-8");
        return false;
    }
    const char *cause = create_lnk(&wide);
    if (cause) {
        set_err(err, err_cap, cause);
        return false;
    }
    return true;
}
#endif

bool shimmy_desktop_shortcut_stem(const char *title, char *out, size_t out_cap)
{
    if (empty_text(title) || !shimmy_fs_copy_path(out, out_cap, title)) {
        return false;
    }
    for (char *p = out; *p; ++p) {
        if ((unsigned char)*p < CONTROL_END || strchr("<>:\"/\\|?*", *p)) {
            *p = '-';
        }
    }
    return true;
}

/** What the shortcuts of one install share. */
typedef struct {
    const ShimmyGameDescriptor *desc;
    const char *binary_path;
    const char *install_dir;
    const char *icon; /* The icon path on Windows, the icon name or path on Linux. */
    char *err;
    size_t err_cap;
} Shortcut;

#if defined(_WIN32)
/** Buffer sizes of a shortcut file name. */
enum { LNK_STEM_BYTES = 250, LNK_NAME_BYTES = 256 };

/** Writes a shortcut into one of the known folders. */
static bool write_known_folder_lnk(int csidl, const char *lnk_name, const Shortcut *s)
{
    char folder[MAX_PATH];
    char lnk_path[PATH_BYTES];
    if (FAILED(SHGetFolderPathA(NULL, csidl, NULL, 0, folder)) ||
        !shimmy_fs_join(lnk_path, sizeof lnk_path, folder, lnk_name)) {
        set_err(s->err, s->err_cap, "cannot find the folder for a shortcut");
        return false;
    }
    return shimmy_desktop_write_windows_lnk(lnk_path, s->binary_path, s->install_dir, s->icon, s->desc->title, s->err,
                                            s->err_cap);
}

/** Writes the Desktop and Start Menu shortcuts that were asked for. */
static bool register_windows(const Shortcut *s, bool desktop, bool menu)
{
    char stem[LNK_STEM_BYTES];
    char lnk_name[LNK_NAME_BYTES];
    if (!shimmy_desktop_shortcut_stem(s->desc->title, stem, sizeof stem) ||
        !shimmy_format(lnk_name, sizeof lnk_name, "%s.lnk", stem)) {
        set_err(s->err, s->err_cap, "the game title cannot name a shortcut");
        return false;
    }
    if (desktop && !write_known_folder_lnk(CSIDL_DESKTOPDIRECTORY, lnk_name, s))
        return false;
    return !menu || write_known_folder_lnk(CSIDL_PROGRAMS, lnk_name, s);
}
#else
/** Resolves the XDG data folder from the two variables, or says why it cannot. */
static bool resolve_data_home(const char *xdg, const char *home, char *out, const Shortcut *s)
{
    if (!empty_text(xdg)) {
        if (!shimmy_fs_copy_path(out, PATH_BYTES, xdg)) {
            set_err(s->err, s->err_cap, "XDG_DATA_HOME path too long");
            return false;
        }
        shimmy_fs_strip_seps(out);
        return true;
    }
    if (!empty_text(home)) {
        if (!shimmy_fs_join(out, PATH_BYTES, home, ".local/share")) {
            set_err(s->err, s->err_cap, "XDG_DATA_HOME path too long");
            return false;
        }
        return true;
    }
    set_err(s->err, s->err_cap, "cannot resolve HOME or XDG_DATA_HOME");
    return false;
}

/** Writes the application menu entry. */
static bool write_menu_entry(const Shortcut *s, const char *data_home)
{
    char desktop_file[PATH_BYTES];
    int n = shimmy_format_len(desktop_file, sizeof desktop_file, "%s/applications/%s.desktop", data_home, s->desc->id);
    if (n <= 0 || (size_t)n >= sizeof desktop_file) {
        set_err(s->err, s->err_cap, "application menu shortcut path too long");
        return false;
    }
    return shimmy_desktop_write_linux_desktop_entry(desktop_file, s->desc, s->binary_path, s->install_dir, s->icon,
                                                    s->err, s->err_cap);
}

/** Writes the Desktop icon. A session without a Desktop folder shows none, so there is none to make. */
static bool write_desktop_icon(const Shortcut *s, const char *home)
{
    char leaf[DESKTOP_LEAF_BYTES];
    char desktop_dir[PATH_BYTES];
    char desktop_file[PATH_BYTES];
    int n = snprintf(leaf, sizeof leaf, "%s.desktop", s->desc->id);
    bool leaf_fits = n > 0 && (size_t)n < sizeof leaf;
    if (!leaf_fits || !shimmy_fs_join(desktop_dir, sizeof desktop_dir, home, "Desktop") ||
        !shimmy_fs_join(desktop_file, sizeof desktop_file, desktop_dir, leaf)) {
        set_err(s->err, s->err_cap, "desktop shortcut path too long");
        return false;
    }
    if (!shimmy_fs_is_dir(desktop_dir)) {
        return true;
    }
    return shimmy_desktop_write_linux_desktop_entry(desktop_file, s->desc, s->binary_path, s->install_dir, s->icon,
                                                    s->err, s->err_cap);
}

/** Puts the embedded game icon into the hicolor theme. */
static bool write_theme_icon(const Shortcut *s, const char *data_home)
{
    char written_icon[PATH_BYTES];
    return shimmy_desktop_write_hicolor_icon(data_home, s->desc->id, s->desc->game_icon_png,
                                             s->desc->game_icon_png_size, ICON_SIDE_PX, written_icon,
                                             sizeof written_icon, s->err, s->err_cap);
}

/** Writes the theme icon, the menu entry and the Desktop icon that were asked for. */
static bool register_linux(Shortcut *s, bool desktop, bool menu)
{
    char data_home[PATH_BYTES];
    const char *xdg = shimmy_host_env("XDG_DATA_HOME");
    const char *home = shimmy_host_env("HOME");
    if (!resolve_data_home(xdg, home, data_home, s)) {
        return false;
    }

    bool own_icon = !empty_text(s->icon);
    if (!own_icon) {
        s->icon = s->desc->id;
    }
    bool themed = s->desc->game_icon_png && s->desc->game_icon_png_size >= PNG_SIGNATURE_BYTES && !own_icon;
    if (themed && !write_theme_icon(s, data_home)) {
        return false;
    }
    if (menu && !write_menu_entry(s, data_home)) {
        return false;
    }
    if (desktop && !empty_text(home)) {
        return write_desktop_icon(s, home);
    }
    return true;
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
    Shortcut s = {desc, binary_path, install_dir, icon_path, err, err_cap};

#if defined(_WIN32)
    return register_windows(&s, create_desktop_shortcut, create_menu_shortcut);
#else
    return register_linux(&s, create_desktop_shortcut, create_menu_shortcut);
#endif
}

#if defined(_WIN32)
/** Starts the game as a process of its own. */
static bool launch_platform(const char *binary_path, const char *working_dir, char *err, size_t err_cap)
{
    wchar_t w_bin[MAX_PATH];
    wchar_t w_dir[MAX_PATH];
    if (!utf8_to_wide(binary_path, w_bin, MAX_PATH)) {
        set_err(err, err_cap, "UTF-8 conversion failed");
        return false;
    }
    const wchar_t *dir_ptr = NULL;
    if (!empty_text(working_dir)) {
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
}
#else
/** The exit codes of a child that could not start the game. */
enum { EXIT_CAUSE_SENT = 127, EXIT_CAUSE_LOST = 126 };

/** Runs in the forked child: tells the parent why the start failed and ends. */
static void launch_failed(int report_fd)
{
    int cause = errno;
    ssize_t sent = shimmy_posix()->write_fd(report_fd, &cause, sizeof cause);
    shimmy_posix()->leave(sent == (ssize_t)sizeof cause ? EXIT_CAUSE_SENT : EXIT_CAUSE_LOST);
}

/** Runs in the first child: forks the game, so nobody has to reap it. */
static void run_child(char *program, const char *working_dir, int report_fd)
{
    pid_t game = shimmy_posix()->fork_child();
    if (game < 0) {
        launch_failed(report_fd);
        return;
    }
    if (game > 0) {
        shimmy_posix()->leave(0);
        return;
    }
    if (!empty_text(working_dir) && shimmy_posix()->change_dir(working_dir) != 0) {
        launch_failed(report_fd);
        return;
    }
    char *argv[2] = {program, NULL};
    shimmy_posix()->run_program(program, argv);
    launch_failed(report_fd);
}

/** Forks once both ends of the report pipe close on exec, or answers -1. */
static pid_t fork_reporter(const int *report)
{
    const ShimmyPosix *os = shimmy_posix();
    if (os->close_on_exec(report[0]) != 0 || os->close_on_exec(report[1]) != 0) {
        return -1;
    }
    return os->fork_child();
}

/** Reads what the game end of the pipe said, reaps the first child and tells how it went. */
static bool await_start(int report_fd, pid_t pid, char *err, size_t err_cap)
{
    const ShimmyPosix *os = shimmy_posix();
    int cause = 0;
    ssize_t got;
    do {
        got = os->read_fd(report_fd, &cause, sizeof cause);
    } while (got < 0 && errno == EINTR);
    os->close_fd(report_fd);
    while (os->wait_for(pid) < 0 && errno == EINTR) {
    }
    if (got == 0) {
        return true;
    }
    set_err(err, err_cap, got == (ssize_t)sizeof cause ? strerror(cause) : "the game did not start");
    return false;
}

/** Starts the game as a grandchild. Its end of the pipe closes on a successful exec, so the parent
 * reads either the cause of a failure or nothing. */
static bool launch_platform(const char *binary_path, const char *working_dir, char *err, size_t err_cap)
{
    const ShimmyPosix *os = shimmy_posix();
    char program[EXEC_TEXT_BYTES];
    if (!shimmy_format(program, sizeof program, "%s", binary_path)) {
        set_err(err, err_cap, "the game binary path is too long");
        return false;
    }
    int report[2];
    if (os->open_pipe(report) != 0) {
        set_err(err, err_cap, strerror(errno));
        return false;
    }
    pid_t pid = fork_reporter(report);
    if (pid < 0) {
        set_err(err, err_cap, strerror(errno));
        os->close_fd(report[0]);
        os->close_fd(report[1]);
        return false;
    }
    if (pid == 0) {
        /* A child never returns from here on a real system. */
        run_child(program, working_dir, report[1]);
        return false;
    }
    os->close_fd(report[1]);
    return await_start(report[0], pid, err, err_cap);
}
#endif

bool shimmy_desktop_launch_binary(const char *binary_path,
                                  const char *working_dir,
                                  char *err,
                                  size_t err_cap)
{
    char raw_binary[EXEC_TEXT_BYTES];
    if (!shimmy_desktop_exec_to_path(binary_path, raw_binary, sizeof raw_binary, err, err_cap)) {
        return false;
    }
    return launch_platform(raw_binary, working_dir, err, err_cap);
}

/* --- Minimal plain C uncompressed RGBA PNG writer (zero external libs) --- */

/** Computes the Adler-32 checksum of a zlib stream. */
static uint32_t png_adler32(const uint8_t *data, size_t len)
{
    uint32_t a = 1u;
    uint32_t b = 0u;
    for (size_t i = 0; i < len; ++i) {
        a = (a + data[i]) % ADLER_MODULUS;
        b = (b + a) % ADLER_MODULUS;
    }
    return (b << HALF_BITS) | a;
}

/** Writes a big endian 32 bit number. */
static void put_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)((v >> TOP_BITS) & BYTE_MASK);
    p[1] = (uint8_t)((v >> HALF_BITS) & BYTE_MASK);
    p[2] = (uint8_t)((v >> BYTE_BITS) & BYTE_MASK);
    p[THREE_BYTE_TAIL] = (uint8_t)(v & BYTE_MASK);
}

/** Appends one PNG chunk (length, type, data, CRC) at dst and answers the bytes written. */
static size_t put_png_chunk(uint8_t *dst, const char *type, const uint8_t *data, size_t len)
{
    put_be32(dst, (uint32_t)len);
    memcpy(dst + CHUNK_LENGTH_BYTES, type, CHUNK_TAG_BYTES);
    if (len > 0) {
        memcpy(dst + CHUNK_DATA_AT, data, len);
    }

    uint32_t crc = CRC_ALL;
    for (size_t i = 0; i < CHUNK_TAG_BYTES + len; ++i) {
        crc ^= dst[CHUNK_LENGTH_BYTES + i];
        for (uint32_t b = 0; b < BYTE_BITS; ++b) {
            crc = (crc & 1u) ? ((crc >> 1) ^ CRC_POLYNOMIAL) : (crc >> 1);
        }
    }
    put_be32(dst + CHUNK_DATA_AT + len, crc ^ CRC_ALL);
    return CHUNK_OVERHEAD + len;
}

/** The pixels of an image to encode. */
typedef struct {
    const uint8_t *rgba;
    int width;
    int height;
} Image;

/** Prefixes every row with the filter type None, into memory the caller frees. */
static uint8_t *filtered_rows(const Image *image, size_t *size)
{
    size_t line = (size_t)image->width * PIXEL_BYTES;
    size_t row_bytes = line + 1u;
    *size = row_bytes * (size_t)image->height;
    uint8_t *raw = (uint8_t *)malloc(*size);
    if (!raw) {
        return NULL;
    }
    for (int y = 0; y < image->height; ++y) {
        uint8_t *dst = raw + (size_t)y * row_bytes;
        dst[0] = 0; /* Filter type None */
        memcpy(dst + 1, image->rgba + (size_t)y * line, line);
    }
    return raw;
}

/** Writes one stored deflate block and returns the bytes written. */
static size_t put_stored_block(uint8_t *dst, const uint8_t *data, size_t chunk, bool last)
{
    size_t pos = 0;
    dst[pos++] = last ? 1 : 0;
    uint16_t len16 = (uint16_t)chunk;
    uint16_t nlen16 = (uint16_t)(~len16);
    dst[pos++] = (uint8_t)(len16 & BYTE_MASK);
    dst[pos++] = (uint8_t)(((unsigned)len16 >> BYTE_BITS) & BYTE_MASK);
    dst[pos++] = (uint8_t)(nlen16 & BYTE_MASK);
    dst[pos++] = (uint8_t)(((unsigned)nlen16 >> BYTE_BITS) & BYTE_MASK);
    memcpy(dst + pos, data, chunk);
    return pos + chunk;
}

/** Wraps bytes in a zlib stream of stored blocks, into memory the caller frees. */
static uint8_t *stored_zlib(const uint8_t *raw, size_t raw_size, size_t *len)
{
    size_t block_count = (raw_size + STORED_MAX - 1u) / STORED_MAX;
    if (block_count == 0) {
        block_count = 1;
    }
    size_t zlib_size = ZLIB_HEADER_BYTES + raw_size + block_count * STORED_HEADER_BYTES + ADLER_BYTES;
    uint8_t *zbuf = (uint8_t *)malloc(zlib_size);
    if (!zbuf) {
        return NULL;
    }

    size_t pos = 0;
    zbuf[pos++] = ZLIB_CMF; /* zlib CMF: deflate 32K window */
    zbuf[pos++] = ZLIB_FLG; /* zlib FLG: no dict, check bits */

    size_t offset = 0;
    while (offset < raw_size) {
        size_t chunk = raw_size - offset;
        if (chunk > STORED_MAX) {
            chunk = STORED_MAX;
        }
        pos += put_stored_block(zbuf + pos, raw + offset, chunk, offset + chunk >= raw_size);
        offset += chunk;
    }
    put_be32(zbuf + pos, png_adler32(raw, raw_size));
    *len = pos + ADLER_BYTES;
    return zbuf;
}

/** Frames a zlib stream as a PNG file, into memory the caller frees. */
static uint8_t *png_file(const Image *image, const uint8_t *zbuf, size_t zlib_len, size_t *out_size)
{
    uint8_t ihdr[IHDR_BYTES];
    put_be32(ihdr, (uint32_t)image->width);
    put_be32(ihdr + IHDR_HEIGHT_AT, (uint32_t)image->height);
    ihdr[IHDR_DEPTH_AT] = IHDR_BIT_DEPTH;
    ihdr[IHDR_COLOR_AT] = IHDR_RGBA;
    ihdr[IHDR_COMPRESSION_AT] = 0;
    ihdr[IHDR_FILTER_AT] = 0;
    ihdr[IHDR_INTERLACE_AT] = 0;

    size_t png_cap = sizeof PNG_SIGNATURE + (CHUNK_OVERHEAD + sizeof ihdr) + (CHUNK_OVERHEAD + zlib_len) +
                     CHUNK_OVERHEAD;
    uint8_t *png = (uint8_t *)malloc(png_cap);
    if (!png) {
        return NULL;
    }
    size_t n = 0;
    memcpy(png, PNG_SIGNATURE, sizeof PNG_SIGNATURE);
    n += sizeof PNG_SIGNATURE;
    n += put_png_chunk(png + n, "IHDR", ihdr, sizeof ihdr);
    n += put_png_chunk(png + n, "IDAT", zbuf, zlib_len);
    n += put_png_chunk(png + n, "IEND", NULL, 0);
    *out_size = n;
    return png;
}

/** Encodes RGBA8888 pixels into a malloc'd PNG the caller frees. */
static uint8_t *encode_rgba_png(const Image *image, size_t *out_size, Err err)
{
    *out_size = 0;
    /* The bound keeps every size below in 32 bits. */
    bool no_pixels = !image->rgba || image->width <= 0 || image->height <= 0;
    bool too_big = image->width > PNG_SIDE_MAX || image->height > PNG_SIDE_MAX;
    if (no_pixels || too_big) {
        refuse(err, "invalid PNG image parameters");
        return NULL;
    }
    size_t raw_size = 0;
    uint8_t *raw = filtered_rows(image, &raw_size);
    if (!raw) {
        refuse(err, "out of memory encoding PNG");
        return NULL;
    }
    size_t zlib_len = 0;
    uint8_t *zbuf = stored_zlib(raw, raw_size, &zlib_len);
    free(raw);
    if (!zbuf) {
        refuse(err, "out of memory encoding PNG zlib stream");
        return NULL;
    }
    uint8_t *png = png_file(image, zbuf, zlib_len, out_size);
    free(zbuf);
    if (!png) {
        refuse(err, "out of memory encoding PNG");
    }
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
    Image image = {rgba, width, height};
    uint8_t *png = encode_rgba_png(&image, &png_size, (Err){err, err_cap});
    if (!png) {
        return false;
    }
    bool ok = shimmy_fs_write(path, png, png_size, err, err_cap);
    free(png);
    return ok;
}

/* --- Windows .ico holding one PNG image, and the shortcut icon choice --- */

/** Writes a little endian 16 bit number. */
static void put_le16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & BYTE_MASK);
    p[1] = (uint8_t)(((uint32_t)v >> BYTE_BITS) & BYTE_MASK);
}

/** Writes a little endian 32 bit number. */
static void put_le32(uint8_t *p, uint32_t v)
{
    put_le16(p, (uint16_t)(v & HALF_MASK));
    put_le16(p + 2, (uint16_t)((v >> HALF_BITS) & HALF_MASK));
}

/** Reads a big endian 32 bit number. */
static uint32_t get_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << TOP_BITS) | ((uint32_t)p[1] << HALF_BITS) | ((uint32_t)p[2] << BYTE_BITS) |
           (uint32_t)p[THREE_BYTE_TAIL];
}

bool shimmy_desktop_path_is_png(const char *path)
{
    if (!path || strlen(path) < PNG_NAME_MIN) {
        return false;
    }
    return has_suffix_ci(path, ".png");
}

const char *shimmy_desktop_windows_icon_location(const char *icon_path,
                                                 const char *binary_path,
                                                 int *out_index)
{
    if (out_index) {
        *out_index = 0;
    }
    if (empty_text(icon_path) || shimmy_desktop_path_is_png(icon_path)) {
        return binary_path;
    }
    return icon_path;
}

bool shimmy_desktop_windows_backslashes(const char *path, char *out, size_t out_cap)
{
    if (no_room(out, out_cap)) {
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

/** Tells whether bytes start like a PNG that an icon can hold. */
static bool is_png_image(const uint8_t *png_bytes, size_t png_size)
{
    if (!png_bytes || png_size < PNG_MIN_BYTES || png_size > CRC_ALL - ICO_HEAD) {
        return false;
    }
    return memcmp(png_bytes, PNG_SIGNATURE, sizeof PNG_SIGNATURE) == 0 &&
           memcmp(png_bytes + PNG_TAG_AT, "IHDR", CHUNK_TAG_BYTES) == 0;
}

/** Returns the byte an icon entry stores for a side, where 0 stands for 256 or more. */
static uint8_t ico_side(uint32_t side)
{
    return (uint8_t)(side >= ICO_SIDE_WRAP ? 0 : side);
}

/** Writes ICONDIR and its one ICONDIRENTRY. */
static void put_ico_head(uint8_t *head, uint32_t width, uint32_t height, size_t png_size)
{
    put_le16(head, 0);
    put_le16(head + ICO_TYPE_AT, 1);
    put_le16(head + ICO_COUNT_AT, 1);
    head[ICO_WIDTH_AT] = ico_side(width);
    head[ICO_HEIGHT_AT] = ico_side(height);
    head[ICO_COLORS_AT] = 0;
    head[ICO_RESERVED_AT] = 0;
    put_le16(head + ICO_PLANES_AT, 1);
    put_le16(head + ICO_BITS_AT, ICO_BITS);
    put_le32(head + ICO_SIZE_AT, (uint32_t)png_size);
    put_le32(head + ICO_OFFSET_AT, ICO_HEAD);
}

bool shimmy_write_png_ico(const char *path,
                          const uint8_t *png_bytes,
                          size_t png_size,
                          char *err,
                          size_t err_cap)
{
    if (empty_text(path) || !is_png_image(png_bytes, png_size)) {
        set_err(err, err_cap, "icon image is not a PNG");
        return false;
    }
    uint32_t w = get_be32(png_bytes + PNG_WIDTH_AT);
    uint32_t h = get_be32(png_bytes + PNG_HEIGHT_AT);
    if (w == 0 || h == 0) {
        set_err(err, err_cap, "icon PNG has no pixels");
        return false;
    }

    uint8_t *head = (uint8_t *)malloc(ICO_HEAD + png_size);
    if (!head) {
        set_err(err, err_cap, "out of memory writing the icon");
        return false;
    }
    put_ico_head(head, w, h, png_size);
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
    if (empty_text(install_dir) || no_room(out_path, out_cap)) {
        set_err(err, err_cap, "invalid shortcut icon parameters");
        return false;
    }
    if (!png_bytes || png_size < PNG_SIGNATURE_BYTES) {
        set_err(err, err_cap, "no shortcut icon image");
        return false;
    }

    const char *name = empty_text(id) ? "icon" : id;
    const char *extension = windows_ico ? "ico" : "png";
    char path[EXEC_TEXT_BYTES];
    int pn = snprintf(path, sizeof path, "%s/%s.%s", install_dir, name, extension);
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
    char png_path[EXEC_TEXT_BYTES];
    if (!shimmy_desktop_save_shortcut_icon(install_dir, id, png_bytes, png_size, false,
                                           png_path, sizeof png_path, err, err_cap)) {
        if (shortcut_path && shortcut_cap > 0) {
            shortcut_path[0] = '\0';
        }
        return false;
    }
    if (!windows_ico) {
        if (no_room(shortcut_path, shortcut_cap) || strlen(png_path) >= shortcut_cap) {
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
