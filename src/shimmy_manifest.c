/* SPDX-License-Identifier: MIT */
#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "shimmy/manifest.h"

#include "shimmy/desktop.h"
#include "shimmy/shimmy.h"
#include "shimmy_fs.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MANIFEST_MAX_BYTES (64u * 1024u * 1024u)
#define JSON_MAX_DEPTH 16

static void set_err(char *err, size_t cap, const char *what, const char *detail)
{
    if (!err || !cap)
        return;
    char clipped[200];
    size_t dn = detail ? strlen(detail) : 0;
    if (dn >= sizeof clipped)
        dn = sizeof clipped - 1;
    if (dn)
        memcpy(clipped, detail, dn);
    clipped[dn] = '\0';
    if (snprintf(err, cap, "%s%s%s", what, clipped[0] ? ": " : "", clipped) < 0)
        err[0] = '\0';
}

/* ---- string lists ----------------------------------------------------------------------- */

typedef struct {
    char **v;
    size_t n;
    size_t cap;
} StrList;

static bool list_push(StrList *l, const char *s)
{
    if (l->n == l->cap) {
        size_t cap = l->cap ? l->cap * 2 : 16;
        char **grown = (char **)realloc(l->v, cap * sizeof *grown);
        if (!grown)
            return false;
        l->v = grown;
        l->cap = cap;
    }
    char *copy = (char *)malloc(strlen(s) + 1);
    if (!copy)
        return false;
    memcpy(copy, s, strlen(s) + 1);
    l->v[l->n++] = copy;
    return true;
}

static void list_free(StrList *l)
{
    for (size_t i = 0; i < l->n; ++i)
        free(l->v[i]);
    free(l->v);
    l->v = NULL;
    l->n = l->cap = 0;
}

static int cmp_str(const void *a, const void *b)
{
    return strcmp(*(char *const *)a, *(char *const *)b);
}

/* Sorts and drops duplicates. */
static void list_normalize(StrList *l)
{
    if (l->n < 2)
        return;
    qsort(l->v, l->n, sizeof l->v[0], cmp_str);
    size_t out = 1;
    for (size_t i = 1; i < l->n; ++i) {
        if (strcmp(l->v[i], l->v[out - 1]) == 0)
            free(l->v[i]);
        else
            l->v[out++] = l->v[i];
    }
    l->n = out;
}

uint32_t shimmy_pack_schema_version(const ShimmyGameDescriptor *desc)
{
    return (desc && desc->pack_schema_version) ? desc->pack_schema_version : 1;
}

/* ---- lifetime --------------------------------------------------------------------------- */

static void pack_free(ShimmyManifestPack *p)
{
    for (size_t i = 0; i < p->owned_count; ++i)
        free(p->owned_files[i]);
    free(p->owned_files);
    memset(p, 0, sizeof *p);
}

static void binary_free(ShimmyManifest *m)
{
    for (size_t i = 0; i < m->binary_count; ++i)
        free(m->binary_files[i]);
    free(m->binary_files);
    m->binary_files = NULL;
    m->binary_count = 0;
}

void shimmy_manifest_init(ShimmyManifest *m)
{
    if (!m)
        return;
    memset(m, 0, sizeof *m);
    m->format = SHIMMY_MANIFEST_FORMAT;
}

void shimmy_manifest_free(ShimmyManifest *m)
{
    if (!m)
        return;
    for (size_t i = 0; i < m->pack_count; ++i)
        pack_free(&m->packs[i]);
    binary_free(m);
    shimmy_manifest_init(m);
}

/* Moves list into pack storage. The list is emptied. */
static void pack_take_files(ShimmyManifestPack *p, StrList *l)
{
    for (size_t i = 0; i < p->owned_count; ++i)
        free(p->owned_files[i]);
    free(p->owned_files);
    p->owned_files = l->v;
    p->owned_count = l->n;
    l->v = NULL;
    l->n = l->cap = 0;
}

static bool pack_clone(ShimmyManifestPack *dst, const ShimmyManifestPack *src)
{
    *dst = *src;
    dst->owned_files = NULL;
    dst->owned_count = 0;
    StrList l = {0};
    for (size_t i = 0; i < src->owned_count; ++i) {
        if (!list_push(&l, src->owned_files[i])) {
            list_free(&l);
            return false;
        }
    }
    pack_take_files(dst, &l);
    return true;
}

/* ---- lookups ---------------------------------------------------------------------------- */

const ShimmyManifestPack *shimmy_manifest_find_pack_const(const ShimmyManifest *m, const char *key)
{
    if (!m || !key)
        return NULL;
    for (size_t i = 0; i < m->pack_count; ++i) {
        if (strcmp(m->packs[i].edition_key, key) == 0)
            return &m->packs[i];
    }
    return NULL;
}

ShimmyManifestPack *shimmy_manifest_find_pack(ShimmyManifest *m, const char *key)
{
    return (ShimmyManifestPack *)shimmy_manifest_find_pack_const(m, key);
}

size_t shimmy_manifest_count_compatible(const ShimmyManifest *m, uint32_t schema)
{
    size_t n = 0;
    for (size_t i = 0; m && i < m->pack_count; ++i)
        n += m->packs[i].pack_schema_version == schema;
    return n;
}

size_t shimmy_manifest_count_incompatible(const ShimmyManifest *m, uint32_t schema)
{
    return m ? m->pack_count - shimmy_manifest_count_compatible(m, schema) : 0;
}

ShimmyLifecycle shimmy_manifest_classify(const ShimmyManifest *m, const char *const *keys, size_t key_count,
                                         uint32_t schema)
{
    if (!m || m->pack_count == 0)
        return SHIMMY_LIFECYCLE_FRESH;
    if (shimmy_manifest_count_incompatible(m, schema) > 0)
        return SHIMMY_LIFECYCLE_SCHEMA_BUMP;
    if (key_count == 0)
        return SHIMMY_LIFECYCLE_CODE_ONLY;
    for (size_t i = 0; i < key_count; ++i) {
        if (!shimmy_manifest_find_pack_const(m, keys[i]))
            return SHIMMY_LIFECYCLE_ADD_EDITION;
    }
    return SHIMMY_LIFECYCLE_REINSTALL;
}

bool shimmy_manifest_key_valid(const char *key)
{
    if (!key || !key[0] || key[0] == '.' || strlen(key) >= SHIMMY_MANIFEST_KEY_MAX)
        return false;
    for (const char *p = key; *p; ++p) {
        if (!isalnum((unsigned char)*p) && *p != '-' && *p != '_' && *p != '.')
            return false;
    }
    return true;
}

bool shimmy_manifest_pack_dir(const char *root, const char *key, char *out, size_t out_cap)
{
    if (!root || !root[0] || !shimmy_manifest_key_valid(key) || !out || !out_cap)
        return false;
    int n = snprintf(out, out_cap, "%s/%s/%s", root, SHIMMY_PACKS_DIR, key);
    return n > 0 && (size_t)n < out_cap;
}

static bool rel_is_under(const char *rel, const char *prefix)
{
    size_t n = strlen(prefix);
    return strncmp(rel, prefix, n) == 0 && (rel[n] == '\0' || rel[n] == '/' || rel[n] == '\\');
}

bool shimmy_manifest_path_is_sacred(const char *rel, const char *const *preserved, size_t preserved_count)
{
    if (!rel || !rel[0])
        return false;
    if (rel_is_under(rel, SHIMMY_USER_DIR))
        return true;
    for (size_t i = 0; preserved && i < preserved_count; ++i) {
        if (preserved[i] && preserved[i][0] && rel_is_under(rel, preserved[i]))
            return true;
    }
    return false;
}

bool shimmy_manifest_set_binary_files(ShimmyManifest *m, const char *const *files, size_t count)
{
    if (!m)
        return false;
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

typedef struct {
    char *p;
    size_t n;
    size_t cap;
    bool bad;
} Buf;

static void buf_put(Buf *b, const char *s, size_t len)
{
    if (b->bad)
        return;
    if (b->n + len + 1 > b->cap) {
        size_t cap = b->cap ? b->cap : 1024;
        while (b->n + len + 1 > cap)
            cap *= 2;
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

static void buf_str(Buf *b, const char *s)
{
    buf_put(b, s, strlen(s));
}

static void buf_json_string(Buf *b, const char *s)
{
    buf_put(b, "\"", 1);
    for (; *s; ++s) {
        unsigned char c = (unsigned char)*s;
        char esc[8];
        if (c == '"' || c == '\\') {
            esc[0] = '\\';
            esc[1] = (char)c;
            buf_put(b, esc, 2);
        } else if (c < 0x20) {
            snprintf(esc, sizeof esc, "\\u%04x", c);
            buf_put(b, esc, 6);
        } else {
            buf_put(b, (const char *)&c, 1);
        }
    }
    buf_put(b, "\"", 1);
}

static void buf_string_array(Buf *b, char *const *v, size_t n, const char *indent)
{
    if (n == 0) {
        buf_str(b, "[]");
        return;
    }
    buf_str(b, "[\n");
    for (size_t i = 0; i < n; ++i) {
        buf_str(b, indent);
        buf_str(b, "  ");
        buf_json_string(b, v[i]);
        buf_str(b, i + 1 < n ? ",\n" : "\n");
    }
    buf_str(b, indent);
    buf_str(b, "]");
}

char *shimmy_manifest_to_json(const ShimmyManifest *m, size_t *out_len)
{
    if (!m)
        return NULL;
    Buf b = {0};
    char num[32];
    buf_str(&b, "{\n  \"manifest_format\": ");
    snprintf(num, sizeof num, "%u", (unsigned)SHIMMY_MANIFEST_FORMAT);
    buf_str(&b, num);
    buf_str(&b, ",\n  \"game_id\": ");
    buf_json_string(&b, m->game_id);
    buf_str(&b, ",\n  \"version\": ");
    buf_json_string(&b, m->version);
    buf_str(&b, ",\n  \"portable\": ");
    buf_str(&b, m->portable ? "true" : "false");
    buf_str(&b, ",\n  \"binary\": ");
    buf_string_array(&b, m->binary_files, m->binary_count, "  ");
    buf_str(&b, ",\n  \"packs\": ");
    if (m->pack_count == 0) {
        buf_str(&b, "[]");
    } else {
        buf_str(&b, "[\n");
        for (size_t i = 0; i < m->pack_count; ++i) {
            const ShimmyManifestPack *p = &m->packs[i];
            buf_str(&b, "    {\n      \"edition_key\": ");
            buf_json_string(&b, p->edition_key);
            buf_str(&b, ",\n      \"media_sha256\": ");
            buf_json_string(&b, p->media_sha256);
            buf_str(&b, ",\n      \"pack_schema_version\": ");
            snprintf(num, sizeof num, "%u", (unsigned)p->pack_schema_version);
            buf_str(&b, num);
            buf_str(&b, ",\n      \"owned_files\": ");
            buf_string_array(&b, p->owned_files, p->owned_count, "      ");
            buf_str(&b, i + 1 < m->pack_count ? "\n    },\n" : "\n    }\n");
        }
        buf_str(&b, "  ]");
    }
    buf_str(&b, "\n}\n");
    if (b.bad) {
        free(b.p);
        return NULL;
    }
    if (out_len)
        *out_len = b.n;
    return b.p;
}

static bool join_root(char *out, size_t cap, const char *root, const char *leaf)
{
    return shimmy_fs_join(out, cap, root, leaf);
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
    char dir_err[256] = {0};
    char final_path[1024];
    char tmp_path[1024];
    bool ok = shimmy_desktop_mkdir_p(root, dir_err, sizeof dir_err) &&
              join_root(final_path, sizeof final_path, root, SHIMMY_MANIFEST_FILE) &&
              join_root(tmp_path, sizeof tmp_path, root, SHIMMY_MANIFEST_FILE ".tmp");
    if (!ok) {
        set_err(err, err_cap, "manifest path is not usable", dir_err);
        free(json);
        return false;
    }
    char write_err[256] = {0};
    ok = shimmy_fs_write(tmp_path, json, len, write_err, sizeof write_err) && shimmy_fs_rename(tmp_path, final_path);
    free(json);
    if (!ok) {
        shimmy_fs_remove_file(tmp_path);
        set_err(err, err_cap, "cannot write install-manifest.json", write_err);
    }
    return ok;
}

/* ---- JSON reader ------------------------------------------------------------------------ */

typedef struct {
    const char *p;
    const char *end;
    bool bad;
} Json;

static void j_ws(Json *j)
{
    while (j->p < j->end && (*j->p == ' ' || *j->p == '\t' || *j->p == '\n' || *j->p == '\r'))
        ++j->p;
}

static bool j_eat(Json *j, char c)
{
    j_ws(j);
    if (j->p < j->end && *j->p == c) {
        ++j->p;
        return true;
    }
    return false;
}

static void put_utf8(Buf *b, unsigned cp)
{
    char o[4];
    size_t n;
    if (cp < 0x80) {
        o[0] = (char)cp;
        n = 1;
    } else if (cp < 0x800) {
        o[0] = (char)(0xC0 | (cp >> 6));
        o[1] = (char)(0x80 | (cp & 0x3F));
        n = 2;
    } else {
        o[0] = (char)(0xE0 | (cp >> 12));
        o[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        o[2] = (char)(0x80 | (cp & 0x3F));
        n = 3;
    }
    buf_put(b, o, n);
}

/* Parses a string at the cursor into a malloc'd copy. NULL and bad on failure. */
static char *j_string(Json *j)
{
    if (!j_eat(j, '"')) {
        j->bad = true;
        return NULL;
    }
    Buf b = {0};
    buf_put(&b, "", 0);
    while (j->p < j->end && *j->p != '"') {
        char c = *j->p++;
        if (c == '\\') {
            if (j->p >= j->end)
                break;
            char e = *j->p++;
            switch (e) {
            case 'n': buf_put(&b, "\n", 1); break;
            case 't': buf_put(&b, "\t", 1); break;
            case 'r': buf_put(&b, "\r", 1); break;
            case 'b': buf_put(&b, "\b", 1); break;
            case 'f': buf_put(&b, "\f", 1); break;
            case 'u': {
                unsigned cp = 0;
                for (int i = 0; i < 4; ++i) {
                    if (j->p >= j->end || !isxdigit((unsigned char)*j->p)) {
                        j->bad = true;
                        break;
                    }
                    char h = *j->p++;
                    cp = cp * 16 + (unsigned)(isdigit((unsigned char)h) ? h - '0' : (tolower((unsigned char)h) - 'a' + 10));
                }
                if (!j->bad)
                    put_utf8(&b, cp);
                break;
            }
            default: buf_put(&b, &e, 1); break;
            }
        } else {
            buf_put(&b, &c, 1);
        }
        if (j->bad || b.bad)
            break;
    }
    if (j->bad || b.bad || j->p >= j->end) {
        free(b.p);
        j->bad = true;
        return NULL;
    }
    ++j->p; /* closing quote */
    return b.p;
}

static bool j_number(Json *j, uint32_t *out)
{
    j_ws(j);
    if (j->p >= j->end || !isdigit((unsigned char)*j->p)) {
        j->bad = true;
        return false;
    }
    unsigned long long v = 0;
    while (j->p < j->end && isdigit((unsigned char)*j->p)) {
        v = v * 10 + (unsigned)(*j->p++ - '0');
        if (v > 0xFFFFFFFFull) {
            j->bad = true;
            return false;
        }
    }
    *out = (uint32_t)v;
    return true;
}

static void j_skip(Json *j, int depth);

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
        char close = c == '{' ? '}' : ']';
        ++j->p;
        if (j_eat(j, close))
            return;
        for (;;) {
            if (c == '{') {
                free(j_string(j));
                if (j->bad || !j_eat(j, ':')) {
                    j->bad = true;
                    return;
                }
            }
            j_skip(j, depth + 1);
            if (j->bad)
                return;
            if (j_eat(j, close))
                return;
            if (!j_eat(j, ',')) {
                j->bad = true;
                return;
            }
        }
    } else {
        while (j->p < j->end && *j->p != ',' && *j->p != '}' && *j->p != ']' && !isspace((unsigned char)*j->p))
            ++j->p;
    }
}

static void copy_field(char *dst, size_t cap, const char *src)
{
    snprintf(dst, cap, "%s", src ? src : "");
}

static bool j_string_array(Json *j, StrList *out)
{
    if (!j_eat(j, '[')) {
        j->bad = true;
        return false;
    }
    if (j_eat(j, ']'))
        return true;
    for (;;) {
        char *s = j_string(j);
        if (!s)
            return false;
        bool ok = list_push(out, s);
        free(s);
        if (!ok) {
            j->bad = true;
            return false;
        }
        if (j_eat(j, ']'))
            return true;
        if (!j_eat(j, ',')) {
            j->bad = true;
            return false;
        }
    }
}

static bool j_bool(Json *j, bool *out)
{
    j_ws(j);
    if ((size_t)(j->end - j->p) >= 4 && strncmp(j->p, "true", 4) == 0) {
        j->p += 4;
        *out = true;
        return true;
    }
    if ((size_t)(j->end - j->p) >= 5 && strncmp(j->p, "false", 5) == 0) {
        j->p += 5;
        *out = false;
        return true;
    }
    j->bad = true;
    return false;
}

static bool j_pack(Json *j, ShimmyManifestPack *p)
{
    if (!j_eat(j, '{')) {
        j->bad = true;
        return false;
    }
    StrList files = {0};
    if (!j_eat(j, '}')) {
        for (;;) {
            char *name = j_string(j);
            if (!name || !j_eat(j, ':')) {
                free(name);
                j->bad = true;
                break;
            }
            if (strcmp(name, "edition_key") == 0 || strcmp(name, "media_sha256") == 0) {
                char *v = j_string(j);
                if (v) {
                    if (name[0] == 'e')
                        copy_field(p->edition_key, sizeof p->edition_key, v);
                    else
                        copy_field(p->media_sha256, sizeof p->media_sha256, v);
                }
                free(v);
            } else if (strcmp(name, "pack_schema_version") == 0) {
                j_number(j, &p->pack_schema_version);
            } else if (strcmp(name, "owned_files") == 0) {
                list_free(&files);
                j_string_array(j, &files);
            } else {
                j_skip(j, 2);
            }
            free(name);
            if (j->bad)
                break;
            if (j_eat(j, '}'))
                break;
            if (!j_eat(j, ',')) {
                j->bad = true;
                break;
            }
        }
    }
    if (j->bad || !shimmy_manifest_key_valid(p->edition_key)) {
        list_free(&files);
        j->bad = true;
        return false;
    }
    list_normalize(&files);
    pack_take_files(p, &files);
    return true;
}

static bool parse_manifest(const char *text, size_t len, ShimmyManifest *m, char *err, size_t err_cap)
{
    Json j = {text, text + len, false};
    if (!j_eat(&j, '{')) {
        set_err(err, err_cap, "install-manifest.json is not a JSON object", NULL);
        return false;
    }
    bool saw_format = false;
    StrList binary = {0};
    if (!j_eat(&j, '}')) {
        for (;;) {
            char *name = j_string(&j);
            if (!name || !j_eat(&j, ':')) {
                free(name);
                j.bad = true;
                break;
            }
            if (strcmp(name, "manifest_format") == 0) {
                saw_format = j_number(&j, &m->format);
            } else if (strcmp(name, "game_id") == 0 || strcmp(name, "version") == 0) {
                char *v = j_string(&j);
                if (v) {
                    if (name[0] == 'g')
                        copy_field(m->game_id, sizeof m->game_id, v);
                    else
                        copy_field(m->version, sizeof m->version, v);
                }
                free(v);
            } else if (strcmp(name, "portable") == 0) {
                j_bool(&j, &m->portable);
            } else if (strcmp(name, "binary") == 0) {
                list_free(&binary);
                j_string_array(&j, &binary);
            } else if (strcmp(name, "packs") == 0) {
                if (!j_eat(&j, '[')) {
                    j.bad = true;
                } else if (!j_eat(&j, ']')) {
                    for (;;) {
                        if (m->pack_count >= SHIMMY_MANIFEST_MAX_PACKS) {
                            j.bad = true;
                            break;
                        }
                        ShimmyManifestPack *p = &m->packs[m->pack_count];
                        memset(p, 0, sizeof *p);
                        if (!j_pack(&j, p))
                            break;
                        if (shimmy_manifest_find_pack(m, p->edition_key)) {
                            pack_free(p);
                            j.bad = true;
                            break;
                        }
                        ++m->pack_count;
                        if (j_eat(&j, ']'))
                            break;
                        if (!j_eat(&j, ',')) {
                            j.bad = true;
                            break;
                        }
                    }
                }
            } else {
                j_skip(&j, 1);
            }
            free(name);
            if (j.bad)
                break;
            if (j_eat(&j, '}'))
                break;
            if (!j_eat(&j, ',')) {
                j.bad = true;
                break;
            }
        }
    }
    if (!j.bad) {
        j_ws(&j);
        if (j.p != j.end)
            j.bad = true;
    }
    if (j.bad || !saw_format) {
        list_free(&binary);
        set_err(err, err_cap, "install-manifest.json is corrupt", NULL);
        return false;
    }
    if (m->format > SHIMMY_MANIFEST_FORMAT) {
        list_free(&binary);
        set_err(err, err_cap, "install-manifest.json comes from a newer version", NULL);
        return false;
    }
    list_normalize(&binary);
    binary_free(m);
    m->binary_files = binary.v;
    m->binary_count = binary.n;
    return true;
}

ShimmyManifestLoad shimmy_manifest_load(const char *root, ShimmyManifest *m, char *err, size_t err_cap)
{
    if (!m)
        return SHIMMY_MANIFEST_INVALID;
    shimmy_manifest_free(m);
    char path[1024];
    if (!root || !root[0] || !join_root(path, sizeof path, root, SHIMMY_MANIFEST_FILE) || !shimmy_fs_exists(path))
        return SHIMMY_MANIFEST_MISSING;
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

bool shimmy_manifest_ready(const char *root, uint32_t schema, bool *found)
{
    if (found)
        *found = false;
    ShimmyManifest m;
    shimmy_manifest_init(&m);
    char err[128];
    ShimmyManifestLoad r = shimmy_manifest_load(root, &m, err, sizeof err);
    if (found)
        *found = r != SHIMMY_MANIFEST_MISSING;
    bool ok = r == SHIMMY_MANIFEST_LOADED && shimmy_manifest_count_compatible(&m, schema) > 0;
    shimmy_manifest_free(&m);
    return ok;
}

/* ---- pack lifecycle --------------------------------------------------------------------- */

typedef struct {
    const char *dir;
    const char *rel;
    StrList *out;
    bool ok;
} Walk;

static bool walk_dir(const char *dir, const char *rel, StrList *out);

static bool walk_entry(const char *name, bool is_dir, void *userdata)
{
    Walk *w = (Walk *)userdata;
    char child_dir[2048];
    char child_rel[2048];
    if (!shimmy_fs_join(child_dir, sizeof child_dir, w->dir, name) ||
        snprintf(child_rel, sizeof child_rel, "%s/%s", w->rel, name) >= (int)sizeof child_rel) {
        w->ok = false;
        return false;
    }
    if (is_dir) {
        if (!walk_dir(child_dir, child_rel, w->out)) {
            w->ok = false;
            return false;
        }
    } else if (!list_push(w->out, child_rel)) {
        w->ok = false;
        return false;
    }
    return true;
}

/* Collects every file under dir as rel/<name>. */
static bool walk_dir(const char *dir, const char *rel, StrList *out)
{
    Walk w = {dir, rel, out, true};
    return shimmy_fs_list(dir, walk_entry, &w) && w.ok;
}

static bool pack_paths(const char *root, const char *key, char *dest, size_t dest_cap, char *fresh, size_t fresh_cap,
                       char *old, size_t old_cap)
{
    char packs[1024];
    char leaf[128];
    if (!shimmy_manifest_key_valid(key) || !shimmy_fs_join(packs, sizeof packs, root, SHIMMY_PACKS_DIR))
        return false;
    snprintf(leaf, sizeof leaf, "%s", key);
    if (!shimmy_fs_join(dest, dest_cap, packs, leaf))
        return false;
    snprintf(leaf, sizeof leaf, ".%s.new", key);
    if (!shimmy_fs_join(fresh, fresh_cap, packs, leaf))
        return false;
    snprintf(leaf, sizeof leaf, ".%s.old", key);
    return shimmy_fs_join(old, old_cap, packs, leaf);
}

static void drop_tree(const char *path)
{
    char ignore[128];
    shimmy_fs_remove_tree(path, ignore, sizeof ignore);
}

/* Replaces pack storage for key by dropping or updating the entry in m. entry NULL removes it. */
static void manifest_put_pack(ShimmyManifest *m, const char *key, ShimmyManifestPack *entry)
{
    ShimmyManifestPack *cur = shimmy_manifest_find_pack(m, key);
    if (cur) {
        size_t idx = (size_t)(cur - m->packs);
        pack_free(cur);
        if (entry) {
            *cur = *entry;
            memset(entry, 0, sizeof *entry);
        } else {
            memmove(&m->packs[idx], &m->packs[idx + 1], (m->pack_count - idx - 1) * sizeof m->packs[0]);
            --m->pack_count;
            memset(&m->packs[m->pack_count], 0, sizeof m->packs[0]);
        }
    } else if (entry) {
        m->packs[m->pack_count++] = *entry;
        memset(entry, 0, sizeof *entry);
    }
}

bool shimmy_manifest_install_pack(const char *root, ShimmyManifest *m, const char *stage_dir, const char *key,
                                  const char *media_sha256, uint32_t schema, char *err, size_t err_cap)
{
    if (!root || !root[0] || !m || !stage_dir || !stage_dir[0] || !shimmy_manifest_key_valid(key)) {
        set_err(err, err_cap, "invalid pack install request", NULL);
        return false;
    }
    char dest[1024], fresh[1024], old[1024];
    if (!pack_paths(root, key, dest, sizeof dest, fresh, sizeof fresh, old, sizeof old)) {
        set_err(err, err_cap, "pack path is too long", key);
        return false;
    }
    if (!shimmy_manifest_find_pack(m, key) && m->pack_count >= SHIMMY_MANIFEST_MAX_PACKS) {
        set_err(err, err_cap, "too many packs are installed", NULL);
        return false;
    }

    char cause[256] = {0};
    drop_tree(fresh);
    drop_tree(old);
    if (!shimmy_desktop_mkdir_p(fresh, cause, sizeof cause) ||
        !shimmy_desktop_install_staged(stage_dir, fresh, NULL, 0, cause, sizeof cause)) {
        drop_tree(fresh);
        set_err(err, err_cap, "cannot copy the extracted files", cause);
        return false;
    }

    /* The owned list is what the finished folder holds, named from the install root. */
    StrList files = {0};
    char rel[1024];
    snprintf(rel, sizeof rel, "%s/%s", SHIMMY_PACKS_DIR, key);
    if (!walk_dir(fresh, rel, &files)) {
        list_free(&files);
        drop_tree(fresh);
        set_err(err, err_cap, "cannot list the extracted files", NULL);
        return false;
    }
    list_normalize(&files);

    bool had_old = shimmy_fs_exists(dest);
    if (had_old && !shimmy_fs_rename(dest, old)) {
        list_free(&files);
        drop_tree(fresh);
        set_err(err, err_cap, "cannot move the earlier pack aside", key);
        return false;
    }
    if (!shimmy_fs_rename(fresh, dest)) {
        if (had_old)
            shimmy_fs_rename(old, dest);
        list_free(&files);
        drop_tree(fresh);
        set_err(err, err_cap, "cannot move the new pack into place", key);
        return false;
    }

    ShimmyManifestPack entry;
    memset(&entry, 0, sizeof entry);
    snprintf(entry.edition_key, sizeof entry.edition_key, "%s", key);
    snprintf(entry.media_sha256, sizeof entry.media_sha256, "%s", media_sha256 ? media_sha256 : "");
    entry.pack_schema_version = schema;
    pack_take_files(&entry, &files);

    ShimmyManifestPack previous;
    memset(&previous, 0, sizeof previous);
    bool have_prev = false;
    const ShimmyManifestPack *cur = shimmy_manifest_find_pack_const(m, key);
    if (cur) {
        if (!pack_clone(&previous, cur)) {
            /* Undo the swap: the manifest could not keep a way back. */
            drop_tree(dest);
            if (had_old)
                shimmy_fs_rename(old, dest);
            pack_free(&entry);
            set_err(err, err_cap, "ran out of memory", NULL);
            return false;
        }
        have_prev = true;
    }
    manifest_put_pack(m, key, &entry);
    if (!shimmy_manifest_save(root, m, err, err_cap)) {
        drop_tree(dest);
        if (had_old)
            shimmy_fs_rename(old, dest);
        manifest_put_pack(m, key, have_prev ? &previous : NULL);
        return false;
    }
    if (have_prev)
        pack_free(&previous);
    drop_tree(old);
    return true;
}

bool shimmy_manifest_remove_pack(const char *root, ShimmyManifest *m, const char *key, char *err, size_t err_cap)
{
    if (!root || !root[0] || !m || !shimmy_manifest_key_valid(key)) {
        set_err(err, err_cap, "invalid pack removal request", NULL);
        return false;
    }
    ShimmyManifestPack *cur = shimmy_manifest_find_pack(m, key);
    if (!cur)
        return true;
    char dest[1024], fresh[1024], old[1024];
    if (!pack_paths(root, key, dest, sizeof dest, fresh, sizeof fresh, old, sizeof old)) {
        set_err(err, err_cap, "pack path is too long", key);
        return false;
    }
    drop_tree(old);
    bool had = shimmy_fs_exists(dest);
    if (had && !shimmy_fs_rename(dest, old)) {
        set_err(err, err_cap, "cannot move the pack aside", key);
        return false;
    }
    ShimmyManifestPack previous;
    if (!pack_clone(&previous, cur)) {
        if (had)
            shimmy_fs_rename(old, dest);
        set_err(err, err_cap, "ran out of memory", NULL);
        return false;
    }
    manifest_put_pack(m, key, NULL);
    if (!shimmy_manifest_save(root, m, err, err_cap)) {
        if (had)
            shimmy_fs_rename(old, dest);
        manifest_put_pack(m, key, &previous);
        return false;
    }
    pack_free(&previous);
    drop_tree(old);
    drop_tree(fresh);
    return true;
}

bool shimmy_manifest_remove_all_packs(const char *root, ShimmyManifest *m, char *err, size_t err_cap)
{
    while (m && m->pack_count > 0) {
        char key[SHIMMY_MANIFEST_KEY_MAX];
        snprintf(key, sizeof key, "%s", m->packs[0].edition_key);
        if (!shimmy_manifest_remove_pack(root, m, key, err, err_cap))
            return false;
    }
    return true;
}

/* ---- SHA-256 ---------------------------------------------------------------------------- */

typedef struct {
    uint32_t h[8];
    uint64_t total;
    uint8_t block[64];
    size_t fill;
} Sha256;

static const uint32_t K256[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

#define ROR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))

static void sha_init(Sha256 *s)
{
    static const uint32_t init[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                     0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    memcpy(s->h, init, sizeof init);
    s->total = 0;
    s->fill = 0;
}

static void sha_block(Sha256 *s, const uint8_t *b)
{
    uint32_t w[64];
    for (int i = 0; i < 16; ++i)
        w[i] = ((uint32_t)b[i * 4] << 24) | ((uint32_t)b[i * 4 + 1] << 16) | ((uint32_t)b[i * 4 + 2] << 8) |
               (uint32_t)b[i * 4 + 3];
    for (int i = 16; i < 64; ++i) {
        uint32_t s0 = ROR(w[i - 15], 7) ^ ROR(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = ROR(w[i - 2], 17) ^ ROR(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = s->h[0], bb = s->h[1], c = s->h[2], d = s->h[3];
    uint32_t e = s->h[4], f = s->h[5], g = s->h[6], h = s->h[7];
    for (int i = 0; i < 64; ++i) {
        uint32_t t1 = h + (ROR(e, 6) ^ ROR(e, 11) ^ ROR(e, 25)) + ((e & f) ^ (~e & g)) + K256[i] + w[i];
        uint32_t t2 = (ROR(a, 2) ^ ROR(a, 13) ^ ROR(a, 22)) + ((a & bb) ^ (a & c) ^ (bb & c));
        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = bb;
        bb = a;
        a = t1 + t2;
    }
    s->h[0] += a;
    s->h[1] += bb;
    s->h[2] += c;
    s->h[3] += d;
    s->h[4] += e;
    s->h[5] += f;
    s->h[6] += g;
    s->h[7] += h;
}

static void sha_update(Sha256 *s, const uint8_t *data, size_t len)
{
    s->total += len;
    while (len > 0) {
        size_t take = 64 - s->fill;
        if (take > len)
            take = len;
        memcpy(s->block + s->fill, data, take);
        s->fill += take;
        data += take;
        len -= take;
        if (s->fill == 64) {
            sha_block(s, s->block);
            s->fill = 0;
        }
    }
}

static void sha_hex(Sha256 *s, char *out)
{
    uint64_t bits = s->total * 8;
    uint8_t pad = 0x80;
    sha_update(s, &pad, 1);
    pad = 0;
    while (s->fill != 56)
        sha_update(s, &pad, 1);
    uint8_t len[8];
    for (int i = 0; i < 8; ++i)
        len[i] = (uint8_t)(bits >> (56 - 8 * i));
    sha_update(s, len, 8);
    for (int i = 0; i < 8; ++i)
        snprintf(out + i * 8, 9, "%08x", (unsigned)s->h[i]);
}

void shimmy_manifest_sha256_bytes(const void *data, size_t len, char *out, size_t out_cap)
{
    if (!out || out_cap < SHIMMY_SHA256_HEX_LEN + 1)
        return;
    Sha256 s;
    sha_init(&s);
    sha_update(&s, (const uint8_t *)data, len);
    sha_hex(&s, out);
}

bool shimmy_manifest_sha256_file(const char *path, char *out, size_t out_cap)
{
    if (!out || out_cap < SHIMMY_SHA256_HEX_LEN + 1)
        return false;
    out[0] = '\0';
    FILE *f = shimmy_fs_open_read(path);
    if (!f)
        return false;
    Sha256 s;
    sha_init(&s);
    uint8_t buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0)
        sha_update(&s, buf, n);
    bool ok = !ferror(f);
    fclose(f);
    if (ok)
        sha_hex(&s, out);
    return ok;
}
