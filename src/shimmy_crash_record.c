/* SPDX-License-Identifier: MIT */
/* Async-signal-safe record composer and diagnostic address/module helpers. Every function in
 * this file touches only its arguments and the stack: no allocation, no stdio, no locale and no
 * library call, so the POSIX signal handler and the Windows exception filter may call it while
 * the process is crashing. */

#include "shimmy_crash_internal.h"

/** Sizes of the record lines and of the fields of a /proc/self/maps line. */
enum {
    VALUE_LIMIT_BYTES = 256,
    DECIMAL_BASE = 10,
    DECIMAL_DIGITS_MAX = 24,
    NIBBLE_BITS = 4,
    HEX_PREFIX_BYTES = 2,
    HEX_DIGITS_MAX = 16,
    HEX_TEXT_BYTES = 18,
    PERMS_BYTES = 4,
    EXEC_AT = 2,
    VDSO_BYTES = 6,
    DELETED_BYTES = 10,
    SHORT_LINE_BYTES = 128,
    LONG_LINE_BYTES = 256,
    CODE_DIGITS = 8,
    ADDRESS_DIGITS = 16
};

static const uint64_t LOW_NIBBLE = 15u;

/** A line or record being written into a fixed buffer. */
typedef struct {
    char *buf;
    size_t cap;
    size_t used;
    bool overflow;
} Out;

/** Copies at most max_len bytes of a string on one line into dst. */
static void copy_cstr_safe(char *dst, size_t dst_cap, const char *src, size_t max_len)
{
    if (!dst || dst_cap == 0) {
        return;
    }
    size_t i = 0;
    if (src) {
        while (i + 1 < dst_cap && i < max_len && src[i] != '\0') {
            char c = src[i];
            dst[i] = (c == '\n' || c == '\r') ? ' ' : c;
            ++i;
        }
    }
    dst[i] = '\0';
}

/** Counts the bytes of a string, up to limit. */
static size_t cstr_len_safe(const char *s, size_t limit)
{
    size_t n = 0;
    if (s) {
        while (n < limit && s[n] != '\0') {
            ++n;
        }
    }
    return n;
}

/** Tells whether n bytes match. */
static bool bytes_equal(const char *a, const char *b, size_t n)
{
    for (size_t i = 0; i < n; ++i) {
        if (a[i] != b[i]) {
            return false;
        }
    }
    return true;
}

/** Appends n bytes, or marks the buffer as overflowed. */
static void put_bytes(Out *o, const char *s, size_t n)
{
    if (o->overflow) {
        return;
    }
    if (o->used >= o->cap || n > o->cap - o->used - 1) {
        o->overflow = true;
        return;
    }
    for (size_t i = 0; i < n; ++i) {
        o->buf[o->used + i] = s[i];
    }
    o->used += n;
}

/** Appends a string. Every record value must stay on one line. */
static void put_str(Out *o, const char *s)
{
    size_t n = cstr_len_safe(s, VALUE_LIMIT_BYTES);
    for (size_t i = 0; i < n; ++i) {
        char c = (s[i] == '\n' || s[i] == '\r') ? ' ' : s[i];
        put_bytes(o, &c, 1);
    }
}

/** Appends a number in decimal. */
static void put_u64(Out *o, uint64_t v)
{
    char tmp[DECIMAL_DIGITS_MAX];
    size_t n = 0;
    do {
        tmp[n++] = (char)('0' + (int)(v % (uint64_t)DECIMAL_BASE));
        v /= (uint64_t)DECIMAL_BASE;
    } while (v && n < sizeof tmp);
    char rev[DECIMAL_DIGITS_MAX];
    for (size_t i = 0; i < n; ++i) {
        rev[i] = tmp[n - 1 - i];
    }
    put_bytes(o, rev, n);
}

/** Appends a signed number in decimal. */
static void put_i64(Out *o, int64_t v)
{
    if (v < 0) {
        put_bytes(o, "-", 1);
        put_u64(o, (uint64_t)(-(v + 1)) + 1u);
    } else {
        put_u64(o, (uint64_t)v);
    }
}

/** Appends "0x" and a fixed count of hex digits. */
static void put_hex(Out *o, uint64_t v, int digits)
{
    static const char hex[] = "0123456789abcdef";
    char tmp[HEX_TEXT_BYTES];
    tmp[0] = '0';
    tmp[1] = 'x';
    for (int i = 0; i < digits; ++i) {
        tmp[HEX_PREFIX_BYTES + i] = hex[(v >> ((unsigned)NIBBLE_BITS * (unsigned)(digits - 1 - i))) & LOW_NIBBLE];
    }
    put_bytes(o, tmp, (size_t)digits + HEX_PREFIX_BYTES);
}

/** Appends "0x" and as many hex digits as the number needs. */
static void put_hex_compact(Out *o, uint64_t v)
{
    static const char hex[] = "0123456789abcdef";
    char tmp[HEX_TEXT_BYTES];
    size_t n = 0;
    do {
        tmp[n++] = hex[v & LOW_NIBBLE];
        v >>= (unsigned)NIBBLE_BITS;
    } while (v && n < HEX_DIGITS_MAX);
    char out[HEX_TEXT_BYTES];
    out[0] = '0';
    out[1] = 'x';
    for (size_t i = 0; i < n; ++i) {
        out[HEX_PREFIX_BYTES + i] = tmp[n - 1 - i];
    }
    put_bytes(o, out, HEX_PREFIX_BYTES + n);
}

/** Starts a key=value line. */
static void key(Out *o, const char *k)
{
    put_str(o, k);
    put_bytes(o, "=", 1);
}

/** Ends a line. */
static void eol(Out *o)
{
    put_bytes(o, "\n", 1);
}

/* ---- async-signal-safe module address resolution ---- */

bool shimmy_crash_resolve_address(uint64_t address,
                                  const ShimmyCrashModule *modules,
                                  size_t module_count,
                                  ShimmyCrashResolvedAddr *out)
{
    if (!out) {
        return false;
    }
    out->address = address;
    out->module_name[0] = '\0';
    out->module_offset = 0;
    out->resolved = false;
    if (!modules || module_count == 0 || address == 0) {
        return false;
    }
    for (size_t i = 0; i < module_count; ++i) {
        const ShimmyCrashModule *m = &modules[i];
        if (m->size == 0) {
            continue;
        }
        if (address >= m->base && (address - m->base) < m->size) {
            copy_cstr_safe(out->module_name, sizeof out->module_name, m->name, sizeof m->name - 1);
            out->module_offset = address - m->base;
            out->resolved = true;
            return true;
        }
    }
    return false;
}

/* ---- async-signal-safe /proc/self/maps parser ---- */

/** Answers the value of a hex digit, or -1. */
static int hex_digit(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return DECIMAL_BASE + (c - 'a');
    }
    if (c >= 'A' && c <= 'F') {
        return DECIMAL_BASE + (c - 'A');
    }
    return -1;
}

/** One line of the map and how far it was read. */
typedef struct {
    const char *s;
    size_t len;
    size_t pos;
} Cursor;

/** Reads a hex number of at least one digit. */
static bool parse_hex_field(Cursor *at, uint64_t *out)
{
    uint64_t v = 0;
    size_t start = at->pos;
    while (at->pos < at->len) {
        int d = hex_digit(at->s[at->pos]);
        if (d < 0) {
            break;
        }
        v = (v << (unsigned)NIBBLE_BITS) | (uint64_t)d;
        ++at->pos;
    }
    if (at->pos == start) {
        return false;
    }
    *out = v;
    return true;
}

/** Tells whether c separates two fields. */
static bool is_space(char c)
{
    return c == ' ' || c == '\t';
}

/** Moves past spaces and tabs. */
static void skip_spaces(Cursor *at)
{
    while (at->pos < at->len && is_space(at->s[at->pos])) {
        ++at->pos;
    }
}

/** Moves past one field and the spaces after it. */
static void skip_field(Cursor *at)
{
    while (at->pos < at->len && !is_space(at->s[at->pos])) {
        ++at->pos;
    }
    skip_spaces(at);
}

/** Copies the file name of a path. */
static void extract_basename(const char *path, size_t path_len, char *dst, size_t dst_cap)
{
    size_t start = 0;
    for (size_t i = 0; i < path_len; ++i) {
        if (path[i] == '/' || path[i] == '\\') {
            start = i + 1;
        }
    }
    size_t len = path_len - start;
    if (len >= dst_cap) {
        len = dst_cap - 1;
    }
    for (size_t i = 0; i < len; ++i) {
        dst[i] = path[start + i];
    }
    dst[len] = '\0';
}

/** Adds the module being collected to the list, when it is one that runs code. */
static void flush_pending_module(ShimmyProcMapsParser *p, const ShimmyModuleList *list)
{
    if (!p->cur_active) {
        return;
    }
    p->cur_active = false;
    if (!p->cur_has_exec || p->cur_end <= p->cur_base || p->cur_path_len == 0) {
        return;
    }
    if (!list->out || !list->count || *list->count >= list->max) {
        return;
    }
    /* Keep file-backed modules and [vdso]. Skip anonymous [heap]/[stack] or unnamed regions. */
    bool is_file = (p->cur_path[0] == '/');
    bool is_vdso = (p->cur_path_len == VDSO_BYTES && bytes_equal(p->cur_path, "[vdso]", VDSO_BYTES));
    if (!is_file && !is_vdso) {
        return;
    }

    ShimmyCrashModule *m = &list->out[*list->count];
    extract_basename(p->cur_path, p->cur_path_len, m->name, sizeof m->name);
    if (m->name[0] == '\0') {
        return;
    }
    m->base = p->cur_base;
    m->size = p->cur_end - p->cur_base;
    (*list->count)++;
}

void shimmy_crash_proc_maps_init(ShimmyProcMapsParser *p)
{
    if (!p) {
        return;
    }
    p->cur_path[0] = '\0';
    p->cur_path_len = 0;
    p->cur_base = 0;
    p->cur_end = 0;
    p->cur_has_exec = false;
    p->cur_active = false;
}

/** One mapping of the process, as a line of the map names it. */
typedef struct {
    uint64_t start;
    uint64_t end;
    const char *path;
    size_t path_len;
    bool exec;
} Mapping;

/** Reads "start-end perms offset dev inode path". path_len is 0 for an anonymous mapping. */
static bool parse_mapping(const char *line, size_t len, Mapping *out)
{
    Cursor at = {line, len, 0};
    if (!parse_hex_field(&at, &out->start)) {
        return false;
    }
    if (at.pos >= len || line[at.pos] != '-') {
        return false;
    }
    ++at.pos;
    if (!parse_hex_field(&at, &out->end) || out->end <= out->start) {
        return false;
    }
    skip_spaces(&at);
    if (at.pos + PERMS_BYTES > len) {
        return false;
    }
    out->exec = (line[at.pos + EXEC_AT] == 'x');
    skip_field(&at); /* perms */
    skip_field(&at); /* offset */
    skip_field(&at); /* dev */
    skip_field(&at); /* inode */
    out->path = line + at.pos;
    out->path_len = at.pos < len ? len - at.pos : 0;
    return true;
}

/** Drops the " (deleted)" suffix of a path and cuts it to what the parser holds. */
static void fit_path(const ShimmyProcMapsParser *p, Mapping *map)
{
    if (map->path_len > DELETED_BYTES &&
        bytes_equal(map->path + map->path_len - DELETED_BYTES, " (deleted)", DELETED_BYTES)) {
        map->path_len -= DELETED_BYTES;
    }
    if (map->path_len >= sizeof p->cur_path) {
        map->path_len = sizeof p->cur_path - 1;
    }
}

/** Widens the module being collected by one more of its mappings. */
static void extend_module(ShimmyProcMapsParser *p, const Mapping *map)
{
    if (map->start < p->cur_base) {
        p->cur_base = map->start;
    }
    if (map->end > p->cur_end) {
        p->cur_end = map->end;
    }
    if (map->exec) {
        p->cur_has_exec = true;
    }
}

/** Starts collecting the module of this mapping. */
static void start_module(ShimmyProcMapsParser *p, const Mapping *map)
{
    for (size_t i = 0; i < map->path_len; ++i) {
        p->cur_path[i] = map->path[i];
    }
    p->cur_path[map->path_len] = '\0';
    p->cur_path_len = map->path_len;
    p->cur_base = map->start;
    p->cur_end = map->end;
    p->cur_has_exec = map->exec;
    p->cur_active = true;
}

/** Tells whether c ends a line without being part of it. */
static bool is_trailing(char c)
{
    return c == '\n' || c == '\r' || is_space(c);
}

void shimmy_crash_proc_maps_feed_line(ShimmyProcMapsParser *p,
                                      const char *line,
                                      size_t len,
                                      const ShimmyModuleList *list)
{
    if (!p || !line) {
        return;
    }
    while (len > 0 && is_trailing(line[len - 1])) {
        --len;
    }
    Mapping map;
    if (len == 0 || !parse_mapping(line, len, &map)) {
        return;
    }
    if (map.path_len == 0) {
        /* An anonymous mapping ends the group of a file, so unrelated mappings are never merged. */
        flush_pending_module(p, list);
        return;
    }
    fit_path(p, &map);
    if (p->cur_active && p->cur_path_len == map.path_len && bytes_equal(p->cur_path, map.path, map.path_len)) {
        extend_module(p, &map);
        return;
    }
    flush_pending_module(p, list);
    start_module(p, &map);
}

void shimmy_crash_proc_maps_finish(ShimmyProcMapsParser *p, const ShimmyModuleList *list)
{
    if (!p) {
        return;
    }
    flush_pending_module(p, list);
}

size_t shimmy_crash_parse_proc_maps(const char *maps_text, ShimmyCrashModule *out, size_t max_modules)
{
    if (!maps_text || !out || max_modules == 0) {
        return 0;
    }
    ShimmyProcMapsParser p;
    shimmy_crash_proc_maps_init(&p);
    size_t count = 0;
    ShimmyModuleList list = {out, max_modules, &count};
    const char *cur = maps_text;
    while (*cur != '\0') {
        const char *line = cur;
        size_t len = 0;
        while (cur[len] != '\0' && cur[len] != '\n') {
            ++len;
        }
        shimmy_crash_proc_maps_feed_line(&p, line, len, &list);
        cur += len;
        if (*cur == '\n') {
            ++cur;
        }
    }
    shimmy_crash_proc_maps_finish(&p, &list);
    return count;
}

/* ---- async-signal-safe record composition ---- */

/* Reserve room for "end=1\n" plus trailing NUL so diagnostic lines can never break the record. */
#define END_RESERVE 8

/** Appends a whole diagnostic line, or nothing when the end line would no longer fit. */
static bool try_append_line(Out *o, const char *line, size_t line_len)
{
    if (o->overflow || o->used + line_len + END_RESERVE > o->cap) {
        return false;
    }
    for (size_t i = 0; i < line_len; ++i) {
        o->buf[o->used + i] = line[i];
    }
    o->used += line_len;
    return true;
}

/** Appends one stack word or backtrace frame. */
static bool append_resolved_line(Out *o, const char *key_name, const ShimmyCrashResolvedAddr *a)
{
    char line[LONG_LINE_BYTES];
    Out lo = {line, sizeof line, 0, false};
    key(&lo, key_name);
    put_hex(&lo, a->address, ADDRESS_DIGITS);
    if (a->resolved && a->module_name[0] != '\0') {
        put_bytes(&lo, " ", 1);
        put_str(&lo, a->module_name);
        put_bytes(&lo, "+", 1);
        put_hex_compact(&lo, a->module_offset);
    }
    eol(&lo);
    if (lo.overflow) {
        return false;
    }
    return try_append_line(o, line, lo.used);
}

/** Writes a line with a text value. */
static void put_text_line(Out *o, const char *name, const char *value)
{
    key(o, name);
    put_str(o, value);
    eol(o);
}

/** Writes a line with a signed value. */
static void put_number_line(Out *o, const char *name, int64_t value)
{
    key(o, name);
    put_i64(o, value);
    eol(o);
}

/** Writes a line with a hex value of a fixed width. */
static void put_hex_line(Out *o, const char *name, uint64_t value, int digits)
{
    key(o, name);
    put_hex(o, value, digits);
    eol(o);
}

/** Writes what happened: when, where and which fault. */
static void put_core(Out *o, const ShimmyCrashCapture *c)
{
    put_number_line(o, "time_unix", c->time_unix);
    if (c->thread_id) {
        key(o, "thread_id");
        put_u64(o, c->thread_id);
        eol(o);
    }
    if (c->seh_code) {
        put_hex_line(o, "exception_code", c->seh_code, CODE_DIGITS);
        if (c->seh_name) {
            put_text_line(o, "exception_name", c->seh_name);
        }
    }
    if (c->signal) {
        put_number_line(o, "signal", c->signal);
        if (c->signal_name) {
            put_text_line(o, "signal_name", c->signal_name);
        }
        put_number_line(o, "signal_code", c->signal_code);
    }
    put_hex_line(o, "fault_address", c->fault_address, ADDRESS_DIGITS);
    if (c->has_program_counter) {
        put_hex_line(o, "program_counter", c->program_counter, ADDRESS_DIGITS);
    }
    if (c->has_stack_pointer) {
        put_hex_line(o, "stack_pointer", c->stack_pointer, ADDRESS_DIGITS);
    }
}

/** Answers count, held to what the arrays of a capture hold. */
static size_t clamp(size_t count, size_t max)
{
    return count > max ? max : count;
}

/** Writes the registers while they fit. */
static void put_registers(Out *o, const ShimmyCrashCapture *c)
{
    size_t reg_n = clamp(c->register_count, SHIMMY_CRASH_MAX_REGISTERS);
    for (size_t i = 0; i < reg_n; ++i) {
        if (c->registers[i].name[0] == '\0') {
            continue;
        }
        char line[SHORT_LINE_BYTES];
        Out lo = {line, sizeof line, 0, false};
        key(&lo, "reg");
        put_str(&lo, c->registers[i].name);
        put_bytes(&lo, "=", 1);
        put_hex(&lo, c->registers[i].value, ADDRESS_DIGITS);
        eol(&lo);
        if (!lo.overflow && !try_append_line(o, line, lo.used)) {
            break;
        }
    }
}

/** Writes stack words or backtrace frames while they fit. */
static void put_addresses(Out *o, const char *name, const ShimmyCrashResolvedAddr *list, size_t count)
{
    for (size_t i = 0; i < count; ++i) {
        if (!append_resolved_line(o, name, &list[i])) {
            break;
        }
    }
}

/** Writes the loaded modules while they fit. */
static void put_modules(Out *o, const ShimmyCrashCapture *c)
{
    size_t mod_n = clamp(c->module_count, SHIMMY_CRASH_MAX_MODULES);
    for (size_t i = 0; i < mod_n; ++i) {
        if (c->modules[i].name[0] == '\0') {
            continue;
        }
        char line[LONG_LINE_BYTES];
        Out lo = {line, sizeof line, 0, false};
        key(&lo, "module");
        put_hex(&lo, c->modules[i].base, ADDRESS_DIGITS);
        put_bytes(&lo, " ", 1);
        put_hex_compact(&lo, c->modules[i].size);
        put_bytes(&lo, " ", 1);
        put_str(&lo, c->modules[i].name);
        eol(&lo);
        if (!lo.overflow && !try_append_line(o, line, lo.used)) {
            break;
        }
    }
}

size_t shimmy_crash_compose_record(char *buf, size_t cap, const char *header, size_t header_len, const ShimmyCrashCapture *c)
{
    if (!buf || cap < END_RESERVE + 2 || !c) {
        return 0;
    }
    Out o = {buf, cap, 0, false};
    if (header && header_len) {
        put_bytes(&o, header, header_len);
    }
    put_core(&o, c);
    /* Core fields must fit with room left for end=1\n. */
    if (o.overflow || o.used + END_RESERVE > o.cap) {
        return 0;
    }

    /* Crash-time diagnostics: registers, top stack words, backtrace, loaded modules. */
    put_registers(&o, c);
    put_addresses(&o, "stack_word", c->stack_words, clamp(c->stack_word_count, SHIMMY_CRASH_MAX_STACK_WORDS));
    put_addresses(&o, "backtrace", c->backtrace, clamp(c->backtrace_count, SHIMMY_CRASH_MAX_BACKTRACE));
    put_modules(&o, c);

    put_str(&o, "end=1");
    eol(&o);
    if (o.overflow) {
        return 0;
    }
    buf[o.used] = '\0';
    return o.used;
}
