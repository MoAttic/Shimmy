/* SPDX-License-Identifier: MIT */
#include "shimmy/manifest.h"

#include "shimmy/desktop.h"
#include "shimmy_fs.h"
#include "shimmy_format.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MANIFEST_MAX_BYTES ((size_t)64 * 1024 * 1024)
#define JSON_MAX_DEPTH 16

/** Buffer sizes and the limits of the JSON text. */
enum {
    ERROR_DETAIL_BYTES = 200,
    LIST_FIRST_ITEMS = 16,
    BUFFER_FIRST_BYTES = 1024,
    ESCAPE_BYTES = 8,
    UNICODE_ESCAPE_CHARS = 6,
    UNICODE_DIGITS = 4,
    NUMBER_TEXT_BYTES = 32,
    CAUSE_BYTES = 256,
    PATH_BYTES = 1024,
    UTF8_BYTES = 4,
    UTF8_LONG_BYTES = 3,
    DECIMAL_BASE = 10,
    HEX_BASE = 16,
    CONTROL_END = 0x20
};

/* The borders between the UTF-8 lengths and the marks of their bytes. */
static const unsigned UTF8_ONE_END = 0x80u;
static const unsigned UTF8_TWO_END = 0x800u;
static const unsigned UTF8_CONTINUATION = 0x80u;
static const unsigned UTF8_TWO_LEAD = 0xC0u;
static const unsigned UTF8_THREE_LEAD = 0xE0u;
static const unsigned UTF8_PAYLOAD = 0x3Fu;
static const unsigned UTF8_SHIFT = 6u;
static const unsigned UTF8_HIGH_SHIFT = 12u;
static const unsigned SURROGATE_FIRST = 0xD800u;
static const unsigned SURROGATE_LAST = 0xDFFFu;
static const unsigned long long NUMBER_MAX = 0xFFFFFFFFull;
static const char JSON_TRUE[] = "true";
static const char JSON_FALSE[] = "false";

/** Writes what failed and its cause, clipped to the caller's buffer. */
static void set_err(char *err, size_t cap, const char *what, const char *detail)
{
    if (!err || !cap) {
        return;
    }
    char clipped[ERROR_DETAIL_BYTES];
    size_t dn = detail ? strlen(detail) : 0;
    if (dn >= sizeof clipped) {
        dn = sizeof clipped - 1;
    }
    if (dn) {
        memcpy(clipped, detail, dn);
    }
    clipped[dn] = '\0';
    if (shimmy_format_len(err, cap, "%s%s%s", what, clipped[0] ? ": " : "", clipped) < 0) {
        err[0] = '\0';
    }
}

/* ---- string lists ----------------------------------------------------------------------- */

/** A growing list of file names. */
typedef struct {
    char **v;
    size_t n;
    size_t cap;
} StrList;

/** Adds a copy of a name. */
static bool list_push(StrList *l, const char *s)
{
    if (l->n == l->cap) {
        size_t cap = l->cap ? l->cap * 2 : LIST_FIRST_ITEMS;
        char **grown = (char **)realloc((void *)l->v, cap * sizeof *grown);
        if (!grown) {
            return false;
        }
        l->v = grown;
        l->cap = cap;
    }
    char *copy = (char *)malloc(strlen(s) + 1);
    if (!copy) {
        return false;
    }
    memcpy(copy, s, strlen(s) + 1);
    l->v[l->n++] = copy;
    return true;
}

/** Frees the list and its names. */
static void list_free(StrList *l)
{
    for (size_t i = 0; i < l->n; ++i) {
        free(l->v[i]);
    }
    free((void *)l->v);
    l->v = NULL;
    l->n = l->cap = 0;
}

/** Orders two names by their bytes. */
static int cmp_str(const void *a, const void *b)
{
    return strcmp(*(char *const *)a, *(char *const *)b);
}

/** Sorts and drops duplicates. */
static void list_normalize(StrList *l)
{
    if (l->n < 2) {
        return;
    }
    qsort((void *)l->v, l->n, sizeof l->v[0], cmp_str);
    size_t out = 1;
    for (size_t i = 1; i < l->n; ++i) {
        if (strcmp(l->v[i], l->v[out - 1]) == 0) {
            free(l->v[i]);
        } else {
            l->v[out++] = l->v[i];
        }
    }
    l->n = out;
}

/* ---- lifetime --------------------------------------------------------------------------- */

/** Frees the program file list of a manifest. */
static void binary_free(ShimmyManifest *m)
{
    for (size_t i = 0; i < m->binary_count; ++i) {
        free(m->binary_files[i]);
    }
    free((void *)m->binary_files);
    m->binary_files = NULL;
    m->binary_count = 0;
}

void shimmy_manifest_init(ShimmyManifest *m)
{
    if (!m) {
        return;
    }
    memset(m, 0, sizeof *m);
    m->format = SHIMMY_MANIFEST_FORMAT;
}

void shimmy_manifest_free(ShimmyManifest *m)
{
    if (!m) {
        return;
    }
    binary_free(m);
    shimmy_manifest_init(m);
}

bool shimmy_manifest_set_binary_files(ShimmyManifest *m, const char *const *files, size_t count)
{
    if (!m) {
        return false;
    }
    StrList l = {0};
    for (size_t i = 0; i < count; ++i) {
        if (files[i] && files[i][0] && !list_push(&l, files[i])) {
            list_free(&l);
            return false;
        }
    }
    list_normalize(&l);
    binary_free(m);
    m->binary_files = l.v;
    m->binary_count = l.n;
    return true;
}

/* ---- JSON writer ------------------------------------------------------------------------ */

/** A growing text that remembers a failed allocation. */
typedef struct {
    char *p;
    size_t n;
    size_t cap;
    bool bad;
} Buf;

/** Appends bytes and keeps the text terminated. */
static void buf_put(Buf *b, const char *s, size_t len)
{
    if (b->bad) {
        return;
    }
    if (b->n + len + 1 > b->cap) {
        size_t cap = b->cap ? b->cap : BUFFER_FIRST_BYTES;
        while (b->n + len + 1 > cap) {
            cap *= 2;
        }
        char *grown = (char *)realloc(b->p, cap);
        if (!grown) {
            b->bad = true;
            return;
        }
        b->p = grown;
        b->cap = cap;
    }
    memcpy(b->p + b->n, s, len);
    b->n += len;
    b->p[b->n] = '\0';
}

/** Appends a string. */
static void buf_str(Buf *b, const char *s)
{
    buf_put(b, s, strlen(s));
}

/** Appends a string as a quoted JSON string. */
static void buf_json_string(Buf *b, const char *s)
{
    buf_put(b, "\"", 1);
    for (; *s; ++s) {
        unsigned char c = (unsigned char)*s;
        char esc[ESCAPE_BYTES];
        if (c == '"' || c == '\\') {
            esc[0] = '\\';
            esc[1] = (char)c;
            buf_put(b, esc, 2);
        } else if (c < CONTROL_END) {
            shimmy_format_clip(esc, sizeof esc, "\\u%04x", c);
            buf_put(b, esc, UNICODE_ESCAPE_CHARS);
        } else {
            buf_put(b, (const char *)&c, 1);
        }
    }
    buf_put(b, "\"", 1);
}

/** Appends the program files as an array, one to a line. */
static void buf_string_array(Buf *b, char *const *v, size_t n)
{
    if (n == 0) {
        buf_str(b, "[]");
        return;
    }
    buf_str(b, "[\n");
    for (size_t i = 0; i < n; ++i) {
        buf_str(b, "    ");
        buf_json_string(b, v[i]);
        buf_str(b, i + 1 < n ? ",\n" : "\n");
    }
    buf_str(b, "  ]");
}

char *shimmy_manifest_to_json(const ShimmyManifest *m, size_t *out_len)
{
    if (!m) {
        return NULL;
    }
    Buf b = {0};
    char num[NUMBER_TEXT_BYTES];
    buf_str(&b, "{\n  \"manifest_format\": ");
    shimmy_format_clip(num, sizeof num, "%u", (unsigned)SHIMMY_MANIFEST_FORMAT);
    buf_str(&b, num);
    buf_str(&b, ",\n  \"game_id\": ");
    buf_json_string(&b, m->game_id);
    buf_str(&b, ",\n  \"version\": ");
    buf_json_string(&b, m->version);
    buf_str(&b, ",\n  \"portable\": ");
    buf_str(&b, m->portable ? JSON_TRUE : JSON_FALSE);
    buf_str(&b, ",\n  \"binary\": ");
    buf_string_array(&b, m->binary_files, m->binary_count);
    buf_str(&b, "\n}\n");
    if (b.bad) {
        free(b.p);
        return NULL;
    }
    if (out_len) {
        *out_len = b.n;
    }
    return b.p;
}

bool shimmy_manifest_save(const char *root, const ShimmyManifest *m, char *err, size_t err_cap)
{
    if (!root || !root[0] || !m) {
        set_err(err, err_cap, "manifest save needs a root", NULL);
        return false;
    }
    size_t len = 0;
    char *json = shimmy_manifest_to_json(m, &len);
    if (!json) {
        set_err(err, err_cap, "manifest save ran out of memory", NULL);
        return false;
    }
    char dir_err[CAUSE_BYTES] = {0};
    char final_path[PATH_BYTES];
    char tmp_path[PATH_BYTES];
    bool ok = shimmy_desktop_mkdir_p(root, dir_err, sizeof dir_err) &&
              shimmy_fs_join(final_path, sizeof final_path, root, SHIMMY_MANIFEST_FILE) &&
              shimmy_fs_join(tmp_path, sizeof tmp_path, root, SHIMMY_MANIFEST_FILE ".tmp");
    if (!ok) {
        set_err(err, err_cap, "manifest path is not usable", dir_err);
        free(json);
        return false;
    }
    char write_err[CAUSE_BYTES] = {0};
    ok = shimmy_fs_write(tmp_path, json, len, write_err, sizeof write_err) && shimmy_fs_rename(tmp_path, final_path);
    free(json);
    if (!ok) {
        shimmy_fs_remove_file(tmp_path);
        set_err(err, err_cap, "cannot write install-manifest.json", write_err);
    }
    return ok;
}

/* ---- JSON reader ------------------------------------------------------------------------ */

/** A place in the manifest text and whether it has proved corrupt. */
typedef struct {
    const char *p;
    const char *end;
    bool bad;
} Json;

/** Steps over white space. */
static void j_ws(Json *j)
{
    while (j->p < j->end && *j->p != '\0' && strchr(" \t\n\r", *j->p)) {
        ++j->p;
    }
}

/** Takes one expected character after any white space. */
static bool j_eat(Json *j, char c)
{
    j_ws(j);
    if (j->p < j->end && *j->p == c) {
        ++j->p;
        return true;
    }
    return false;
}

/** Appends a code point of the basic plane as UTF-8. */
static void put_utf8(Buf *b, unsigned cp)
{
    char o[UTF8_BYTES];
    size_t n;
    if (cp < UTF8_ONE_END) {
        o[0] = (char)cp;
        n = 1;
    } else if (cp < UTF8_TWO_END) {
        o[0] = (char)(UTF8_TWO_LEAD | (cp >> UTF8_SHIFT));
        o[1] = (char)(UTF8_CONTINUATION | (cp & UTF8_PAYLOAD));
        n = 2;
    } else {
        o[0] = (char)(UTF8_THREE_LEAD | (cp >> UTF8_HIGH_SHIFT));
        o[1] = (char)(UTF8_CONTINUATION | ((cp >> UTF8_SHIFT) & UTF8_PAYLOAD));
        o[2] = (char)(UTF8_CONTINUATION | (cp & UTF8_PAYLOAD));
        n = UTF8_LONG_BYTES;
    }
    buf_put(b, o, n);
}

/** Returns the value of a hex digit. */
static unsigned hex_value(char h)
{
    if (isdigit((unsigned char)h)) {
        return (unsigned)(h - '0');
    }
    return (unsigned)(tolower((unsigned char)h) - 'a' + DECIMAL_BASE);
}

/** Reads the four hex digits of a unicode escape. */
static void j_unicode(Json *j, Buf *b)
{
    unsigned cp = 0;
    for (int i = 0; i < UNICODE_DIGITS; ++i) {
        if (j->p >= j->end || !isxdigit((unsigned char)*j->p)) {
            j->bad = true;
            break;
        }
        cp = cp * HEX_BASE + hex_value(*j->p++);
    }
    /* A zero would end the string early and half a surrogate pair is no character. */
    bool surrogate = cp >= SURROGATE_FIRST && cp <= SURROGATE_LAST;
    if (cp == 0 || surrogate) {
        j->bad = true;
    }
    if (!j->bad) {
        put_utf8(b, cp);
    }
}

/** Reads the character after a backslash. */
static void j_escape(Json *j, Buf *b)
{
    char e = *j->p++;
    switch (e) {
    case 'n': buf_put(b, "\n", 1); break;
    case 't': buf_put(b, "\t", 1); break;
    case 'r': buf_put(b, "\r", 1); break;
    case 'b': buf_put(b, "\b", 1); break;
    case 'f': buf_put(b, "\f", 1); break;
    case 'u': j_unicode(j, b); break;
    case '"':
    case '\\':
    case '/': buf_put(b, &e, 1); break;
    default: j->bad = true; break;
    }
}

/** Reads one character of a string body, escaped or not. A backslash at the end reads nothing more. */
static void j_char(Json *j, Buf *b)
{
    char c = *j->p++;
    if (c == '\\') {
        if (j->p < j->end) {
            j_escape(j, b);
        }
    } else if ((unsigned char)c < CONTROL_END) {
        j->bad = true;
    } else {
        buf_put(b, &c, 1);
    }
}

/** Parses a string at the cursor into a malloc'd copy. NULL and bad on failure. */
static char *j_string(Json *j)
{
    if (!j_eat(j, '"')) {
        j->bad = true;
        return NULL;
    }
    Buf b = {0};
    buf_put(&b, "", 0);
    while (j->p < j->end && *j->p != '"') {
        j_char(j, &b);
        if (j->bad || b.bad) {
            break;
        }
    }
    if (j->bad || b.bad || j->p >= j->end) {
        free(b.p);
        j->bad = true;
        return NULL;
    }
    ++j->p; /* closing quote */
    return b.p;
}

/** Reads a whole number that fits 32 bits. */
static bool j_number(Json *j, uint32_t *out)
{
    j_ws(j);
    if (j->p >= j->end || !isdigit((unsigned char)*j->p)) {
        j->bad = true;
        return false;
    }
    unsigned long long v = 0;
    while (j->p < j->end && isdigit((unsigned char)*j->p)) {
        v = v * DECIMAL_BASE + (unsigned)(*j->p++ - '0');
        if (v > NUMBER_MAX) {
            j->bad = true;
            return false;
        }
    }
    *out = (uint32_t)v;
    return true;
}

/** Tells whether the n bytes at s spell the word. */
static bool is_word(const char *s, size_t n, const char *word)
{
    return n == strlen(word) && memcmp(s, word, n) == 0;
}

/** True for true, false, null and anything built only from the characters of a number. */
static bool scalar_ok(const char *s, size_t n)
{
    if (is_word(s, n, JSON_TRUE) || is_word(s, n, "null") || is_word(s, n, JSON_FALSE)) {
        return true;
    }
    if (n == 0) {
        return false;
    }
    if (!(s[0] == '-' || isdigit((unsigned char)s[0]))) {
        return false;
    }
    for (size_t i = 0; i < n; ++i) {
        if (!s[i] || !strchr("0123456789+-.eE", s[i])) {
            return false;
        }
    }
    return true;
}

/** Tells whether a character ends a number or a literal. */
static bool ends_scalar(char c)
{
    if (c != '\0' && strchr(",}]", c)) {
        return true;
    }
    return isspace((unsigned char)c) != 0;
}

/** Steps over a number or a literal and refuses any other word. */
static void j_skip_scalar(Json *j)
{
    const char *start = j->p;
    while (j->p < j->end && !ends_scalar(*j->p)) {
        ++j->p;
    }
    if (!scalar_ok(start, (size_t)(j->p - start))) {
        j->bad = true;
    }
}

/** Steps over the key of an object member and its colon. */
static bool j_skip_key(Json *j)
{
    free(j_string(j));
    if (j->bad || !j_eat(j, ':')) {
        j->bad = true;
        return false;
    }
    return true;
}

static void j_skip(Json *j, int depth);

/** Steps over the members of an object or an array after its opening mark. */
static void j_skip_members(Json *j, char open, int depth)
{
    char close = open == '{' ? '}' : ']';
    if (j_eat(j, close)) {
        return;
    }
    for (;;) {
        if (open == '{' && !j_skip_key(j)) {
            return;
        }
        j_skip(j, depth + 1);
        if (j->bad || j_eat(j, close)) {
            return;
        }
        if (!j_eat(j, ',')) {
            j->bad = true;
            return;
        }
    }
}

/** Steps over one value of a field this version does not know. */
static void j_skip(Json *j, int depth)
{
    j_ws(j);
    if (depth > JSON_MAX_DEPTH || j->p >= j->end) {
        j->bad = true;
        return;
    }
    char c = *j->p;
    if (c == '"') {
        free(j_string(j));
    } else if (c == '{' || c == '[') {
        ++j->p;
        j_skip_members(j, c, depth);
    } else {
        j_skip_scalar(j);
    }
}

/** Reads a string into a fixed field. One that does not fit is refused, since a cut name names another game. */
static void j_field(Json *j, char *dst, size_t cap)
{
    char *v = j_string(j);
    if (v && !shimmy_fs_copy_path(dst, cap, v)) {
        j->bad = true;
    }
    free(v);
}

/** Reads an array of file names. */
static bool j_string_array(Json *j, StrList *out)
{
    if (!j_eat(j, '[')) {
        j->bad = true;
        return false;
    }
    if (j_eat(j, ']')) {
        return true;
    }
    for (;;) {
        char *s = j_string(j);
        if (!s) {
            return false;
        }
        bool ok = list_push(out, s);
        free(s);
        if (!ok) {
            j->bad = true;
            return false;
        }
        if (j_eat(j, ']')) {
            return true;
        }
        if (!j_eat(j, ',')) {
            j->bad = true;
            return false;
        }
    }
}

/** Takes the word at the cursor when it is there. */
static bool j_word(Json *j, const char *word)
{
    size_t n = strlen(word);
    if ((size_t)(j->end - j->p) < n || strncmp(j->p, word, n) != 0) {
        return false;
    }
    j->p += n;
    return true;
}

/** Reads true or false. */
static void j_bool(Json *j, bool *out)
{
    j_ws(j);
    if (j_word(j, JSON_TRUE)) {
        *out = true;
    } else if (j_word(j, JSON_FALSE)) {
        *out = false;
    } else {
        j->bad = true;
    }
}

/** What the members of a manifest gave besides the fixed fields. */
typedef struct {
    bool saw_format;
    StrList binary;
} Members;

/** Reads the value of one named member. */
static void j_member(Json *j, const char *name, ShimmyManifest *m, Members *members)
{
    if (strcmp(name, "manifest_format") == 0) {
        members->saw_format = j_number(j, &m->format);
    } else if (strcmp(name, "game_id") == 0) {
        j_field(j, m->game_id, sizeof m->game_id);
    } else if (strcmp(name, "version") == 0) {
        j_field(j, m->version, sizeof m->version);
    } else if (strcmp(name, "portable") == 0) {
        j_bool(j, &m->portable);
    } else if (strcmp(name, "binary") == 0) {
        list_free(&members->binary);
        j_string_array(j, &members->binary);
    } else {
        j_skip(j, 1);
    }
}

/** Reads every member after the opening brace of the manifest. */
static void j_members(Json *j, ShimmyManifest *m, Members *members)
{
    if (j_eat(j, '}')) {
        return;
    }
    for (;;) {
        char *name = j_string(j);
        if (!name || !j_eat(j, ':')) {
            free(name);
            j->bad = true;
            return;
        }
        j_member(j, name, m, members);
        free(name);
        if (j->bad || j_eat(j, '}')) {
            return;
        }
        if (!j_eat(j, ',')) {
            j->bad = true;
            return;
        }
    }
}

/** Refuses a manifest of another format and says which way it differs. */
static bool format_known(const ShimmyManifest *m, char *err, size_t err_cap)
{
    if (m->format == SHIMMY_MANIFEST_FORMAT) {
        return true;
    }
    set_err(err, err_cap,
            m->format > SHIMMY_MANIFEST_FORMAT ? "install-manifest.json comes from a newer version"
                                               : "install-manifest.json comes from an older version",
            NULL);
    return false;
}

/** Fills the manifest from its JSON text. */
static bool parse_manifest(const char *text, size_t len, ShimmyManifest *m, char *err, size_t err_cap)
{
    Json j = {text, text + len, false};
    if (!j_eat(&j, '{')) {
        set_err(err, err_cap, "install-manifest.json is not a JSON object", NULL);
        return false;
    }
    Members members = {0};
    j_members(&j, m, &members);
    if (!j.bad) {
        j_ws(&j);
        if (j.p != j.end) {
            j.bad = true;
        }
    }
    if (j.bad || !members.saw_format) {
        list_free(&members.binary);
        set_err(err, err_cap, "install-manifest.json is corrupt", NULL);
        return false;
    }
    if (!format_known(m, err, err_cap)) {
        list_free(&members.binary);
        return false;
    }
    list_normalize(&members.binary);
    binary_free(m);
    m->binary_files = members.binary.v;
    m->binary_count = members.binary.n;
    return true;
}

ShimmyManifestLoad shimmy_manifest_load(const char *root, ShimmyManifest *m, char *err, size_t err_cap)
{
    if (!m) {
        return SHIMMY_MANIFEST_INVALID;
    }
    shimmy_manifest_free(m);
    char path[PATH_BYTES];
    if (!root || !root[0]) {
        return SHIMMY_MANIFEST_MISSING;
    }
    if (!shimmy_fs_join(path, sizeof path, root, SHIMMY_MANIFEST_FILE)) {
        set_err(err, err_cap, "install folder path is too long", NULL);
        return SHIMMY_MANIFEST_INVALID;
    }
    if (!shimmy_fs_exists(path)) {
        return SHIMMY_MANIFEST_MISSING;
    }
    uint8_t *data = NULL;
    size_t size = 0;
    if (!shimmy_fs_read_all(path, MANIFEST_MAX_BYTES, &data, &size)) {
        set_err(err, err_cap, "install-manifest.json is unreadable or empty", NULL);
        return SHIMMY_MANIFEST_INVALID;
    }
    bool ok = parse_manifest((const char *)data, size, m, err, err_cap);
    free(data);
    if (!ok) {
        shimmy_manifest_free(m);
        return SHIMMY_MANIFEST_INVALID;
    }
    return SHIMMY_MANIFEST_LOADED;
}
