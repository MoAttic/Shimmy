/* SPDX-License-Identifier: MIT */
/* Async-signal-safe record composer and diagnostic address/module helpers. Every function in
 * this file touches only its arguments and the stack: no allocation, no stdio, no locale and no
 * library call, so the POSIX signal handler and the Windows exception filter may call it while
 * the process is crashing. */

#include "shimmy_crash_internal.h"

typedef struct {
    char *buf;
    size_t cap;
    size_t used;
    bool overflow;
} Out;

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

static bool bytes_equal(const char *a, const char *b, size_t n)
{
    for (size_t i = 0; i < n; ++i) {
        if (a[i] != b[i]) {
            return false;
        }
    }
    return true;
}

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

static void put_str(Out *o, const char *s)
{
    size_t n = cstr_len_safe(s, 256);
    /* Every record value must stay on one line. */
    for (size_t i = 0; i < n; ++i) {
        char c = (s[i] == '\n' || s[i] == '\r') ? ' ' : s[i];
        put_bytes(o, &c, 1);
    }
}

static void put_u64(Out *o, uint64_t v)
{
    char tmp[24];
    size_t n = 0;
    do {
        tmp[n++] = (char)('0' + (int)(v % 10u));
        v /= 10u;
    } while (v && n < sizeof tmp);
    char rev[24];
    for (size_t i = 0; i < n; ++i) {
        rev[i] = tmp[n - 1 - i];
    }
    put_bytes(o, rev, n);
}

static void put_i64(Out *o, int64_t v)
{
    if (v < 0) {
        put_bytes(o, "-", 1);
        put_u64(o, (uint64_t)(-(v + 1)) + 1u);
    } else {
        put_u64(o, (uint64_t)v);
    }
}

static void put_hex(Out *o, uint64_t v, int digits)
{
    static const char hex[] = "0123456789abcdef";
    char tmp[18];
    tmp[0] = '0';
    tmp[1] = 'x';
    for (int i = 0; i < digits; ++i) {
        tmp[2 + i] = hex[(v >> (4u * (unsigned)(digits - 1 - i))) & 15u];
    }
    put_bytes(o, tmp, (size_t)digits + 2);
}

static void put_hex_compact(Out *o, uint64_t v)
{
    static const char hex[] = "0123456789abcdef";
    char tmp[18];
    size_t n = 0;
    do {
        tmp[n++] = hex[v & 15u];
        v >>= 4;
    } while (v && n < 16);
    char out[18];
    out[0] = '0';
    out[1] = 'x';
    for (size_t i = 0; i < n; ++i) {
        out[2 + i] = tmp[n - 1 - i];
    }
    put_bytes(o, out, 2 + n);
}

static void key(Out *o, const char *k)
{
    put_str(o, k);
    put_bytes(o, "=", 1);
}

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

static int hex_digit(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return 10 + (c - 'a');
    }
    if (c >= 'A' && c <= 'F') {
        return 10 + (c - 'A');
    }
    return -1;
}

static bool parse_hex_field(const char *s, size_t len, size_t *pos, uint64_t *out)
{
    uint64_t v = 0;
    size_t start = *pos;
    while (*pos < len) {
        int d = hex_digit(s[*pos]);
        if (d < 0) {
            break;
        }
        v = (v << 4) | (uint64_t)d;
        ++(*pos);
    }
    if (*pos == start) {
        return false;
    }
    *out = v;
    return true;
}

static void skip_spaces(const char *s, size_t len, size_t *pos)
{
    while (*pos < len && (s[*pos] == ' ' || s[*pos] == '\t')) {
        ++(*pos);
    }
}

static void skip_token(const char *s, size_t len, size_t *pos)
{
    while (*pos < len && s[*pos] != ' ' && s[*pos] != '\t') {
        ++(*pos);
    }
}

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

static void flush_pending_module(ShimmyProcMapsParser *p,
                                 ShimmyCrashModule *out,
                                 size_t max_modules,
                                 size_t *io_count)
{
    if (!p->cur_active) {
        return;
    }
    p->cur_active = false;
    if (!p->cur_has_exec || p->cur_end <= p->cur_base || p->cur_path_len == 0) {
        return;
    }
    if (!out || !io_count || *io_count >= max_modules) {
        return;
    }
    /* Keep file-backed modules and [vdso]. Skip anonymous [heap]/[stack] or unnamed regions. */
    bool is_file = (p->cur_path[0] == '/');
    bool is_vdso = (p->cur_path_len == 6 && bytes_equal(p->cur_path, "[vdso]", 6));
    if (!is_file && !is_vdso) {
        return;
    }

    ShimmyCrashModule *m = &out[*io_count];
    extract_basename(p->cur_path, p->cur_path_len, m->name, sizeof m->name);
    if (m->name[0] == '\0') {
        return;
    }
    m->base = p->cur_base;
    m->size = p->cur_end - p->cur_base;
    (*io_count)++;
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

void shimmy_crash_proc_maps_feed_line(ShimmyProcMapsParser *p,
                                      const char *line,
                                      size_t len,
                                      ShimmyCrashModule *out,
                                      size_t max_modules,
                                      size_t *io_count)
{
    if (!p || !line) {
        return;
    }
    while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r' || line[len - 1] == ' ' || line[len - 1] == '\t')) {
        --len;
    }
    if (len == 0) {
        return;
    }

    size_t pos = 0;
    uint64_t start = 0;
    uint64_t end = 0;
    if (!parse_hex_field(line, len, &pos, &start)) {
        return;
    }
    if (pos >= len || line[pos] != '-') {
        return;
    }
    ++pos;
    if (!parse_hex_field(line, len, &pos, &end) || end <= start) {
        return;
    }

    skip_spaces(line, len, &pos);
    if (pos + 4 > len) {
        return;
    }
    bool is_exec = (line[pos + 2] == 'x');
    skip_token(line, len, &pos); /* perms */
    skip_spaces(line, len, &pos);
    skip_token(line, len, &pos); /* offset */
    skip_spaces(line, len, &pos);
    skip_token(line, len, &pos); /* dev */
    skip_spaces(line, len, &pos);
    skip_token(line, len, &pos); /* inode */
    skip_spaces(line, len, &pos);

    if (pos >= len) {
        /* Anonymous mapping ends any contiguous file-backed module group unless we wait;
         * flush here so unrelated mappings are never merged. */
        flush_pending_module(p, out, max_modules, io_count);
        return;
    }

    const char *path = line + pos;
    size_t path_len = len - pos;
    /* Strip trailing " (deleted)" suffix if present. */
    if (path_len > 10 && bytes_equal(path + path_len - 10, " (deleted)", 10)) {
        path_len -= 10;
    }
    if (path_len >= sizeof p->cur_path) {
        path_len = sizeof p->cur_path - 1;
    }

    if (p->cur_active && p->cur_path_len == path_len && bytes_equal(p->cur_path, path, path_len)) {
        if (start < p->cur_base) {
            p->cur_base = start;
        }
        if (end > p->cur_end) {
            p->cur_end = end;
        }
        if (is_exec) {
            p->cur_has_exec = true;
        }
        return;
    }

    flush_pending_module(p, out, max_modules, io_count);
    for (size_t i = 0; i < path_len; ++i) {
        p->cur_path[i] = path[i];
    }
    p->cur_path[path_len] = '\0';
    p->cur_path_len = path_len;
    p->cur_base = start;
    p->cur_end = end;
    p->cur_has_exec = is_exec;
    p->cur_active = true;
}

void shimmy_crash_proc_maps_finish(ShimmyProcMapsParser *p,
                                   ShimmyCrashModule *out,
                                   size_t max_modules,
                                   size_t *io_count)
{
    if (!p) {
        return;
    }
    flush_pending_module(p, out, max_modules, io_count);
}

size_t shimmy_crash_parse_proc_maps(const char *maps_text, ShimmyCrashModule *out, size_t max_modules)
{
    if (!maps_text || !out || max_modules == 0) {
        return 0;
    }
    ShimmyProcMapsParser p;
    shimmy_crash_proc_maps_init(&p);
    size_t count = 0;
    const char *cur = maps_text;
    while (*cur != '\0') {
        const char *line = cur;
        size_t len = 0;
        while (cur[len] != '\0' && cur[len] != '\n') {
            ++len;
        }
        shimmy_crash_proc_maps_feed_line(&p, line, len, out, max_modules, &count);
        cur += len;
        if (*cur == '\n') {
            ++cur;
        }
    }
    shimmy_crash_proc_maps_finish(&p, out, max_modules, &count);
    return count;
}

/* ---- async-signal-safe record composition ---- */

/* Reserve room for "end=1\n" plus trailing NUL so diagnostic lines can never break the record. */
#define END_RESERVE 8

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

static bool append_resolved_line(Out *o, const char *key_name, const ShimmyCrashResolvedAddr *a)
{
    char line[256];
    Out lo = {line, sizeof line, 0, false};
    key(&lo, key_name);
    put_hex(&lo, a->address, 16);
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

size_t shimmy_crash_compose_record(char *buf, size_t cap, const char *header, size_t header_len, const ShimmyCrashCapture *c)
{
    if (!buf || cap < END_RESERVE + 2 || !c) {
        return 0;
    }
    Out o = {buf, cap, 0, false};
    if (header && header_len) {
        put_bytes(&o, header, header_len);
    }
    key(&o, "time_unix");
    put_i64(&o, c->time_unix);
    eol(&o);
    if (c->thread_id) {
        key(&o, "thread_id");
        put_u64(&o, c->thread_id);
        eol(&o);
    }
    if (c->seh_code) {
        key(&o, "exception_code");
        put_hex(&o, c->seh_code, 8);
        eol(&o);
        if (c->seh_name) {
            key(&o, "exception_name");
            put_str(&o, c->seh_name);
            eol(&o);
        }
    }
    if (c->signal) {
        key(&o, "signal");
        put_i64(&o, c->signal);
        eol(&o);
        if (c->signal_name) {
            key(&o, "signal_name");
            put_str(&o, c->signal_name);
            eol(&o);
        }
        key(&o, "signal_code");
        put_i64(&o, c->signal_code);
        eol(&o);
    }
    key(&o, "fault_address");
    put_hex(&o, c->fault_address, 16);
    eol(&o);
    if (c->has_program_counter) {
        key(&o, "program_counter");
        put_hex(&o, c->program_counter, 16);
        eol(&o);
    }
    if (c->has_stack_pointer) {
        key(&o, "stack_pointer");
        put_hex(&o, c->stack_pointer, 16);
        eol(&o);
    }
    /* Core fields must fit with room left for end=1\n. */
    if (o.overflow || o.used + END_RESERVE > o.cap) {
        return 0;
    }

    /* Crash-time diagnostics: registers, top stack words, backtrace, loaded modules. */
    size_t reg_n = c->register_count;
    if (reg_n > SHIMMY_CRASH_MAX_REGISTERS) {
        reg_n = SHIMMY_CRASH_MAX_REGISTERS;
    }
    for (size_t i = 0; i < reg_n; ++i) {
        if (c->registers[i].name[0] == '\0') {
            continue;
        }
        char line[128];
        Out lo = {line, sizeof line, 0, false};
        key(&lo, "reg");
        put_str(&lo, c->registers[i].name);
        put_bytes(&lo, "=", 1);
        put_hex(&lo, c->registers[i].value, 16);
        eol(&lo);
        if (!lo.overflow && !try_append_line(&o, line, lo.used)) {
            break;
        }
    }

    size_t stack_n = c->stack_word_count;
    if (stack_n > SHIMMY_CRASH_MAX_STACK_WORDS) {
        stack_n = SHIMMY_CRASH_MAX_STACK_WORDS;
    }
    for (size_t i = 0; i < stack_n; ++i) {
        if (!append_resolved_line(&o, "stack_word", &c->stack_words[i])) {
            break;
        }
    }

    size_t bt_n = c->backtrace_count;
    if (bt_n > SHIMMY_CRASH_MAX_BACKTRACE) {
        bt_n = SHIMMY_CRASH_MAX_BACKTRACE;
    }
    for (size_t i = 0; i < bt_n; ++i) {
        if (!append_resolved_line(&o, "backtrace", &c->backtrace[i])) {
            break;
        }
    }

    size_t mod_n = c->module_count;
    if (mod_n > SHIMMY_CRASH_MAX_MODULES) {
        mod_n = SHIMMY_CRASH_MAX_MODULES;
    }
    for (size_t i = 0; i < mod_n; ++i) {
        if (c->modules[i].name[0] == '\0') {
            continue;
        }
        char line[256];
        Out lo = {line, sizeof line, 0, false};
        key(&lo, "module");
        put_hex(&lo, c->modules[i].base, 16);
        put_bytes(&lo, " ", 1);
        put_hex_compact(&lo, c->modules[i].size);
        put_bytes(&lo, " ", 1);
        put_str(&lo, c->modules[i].name);
        eol(&lo);
        if (!lo.overflow && !try_append_line(&o, line, lo.used)) {
            break;
        }
    }

    put_str(&o, "end=1");
    eol(&o);
    if (o.overflow) {
        return 0;
    }
    buf[o.used] = '\0';
    return o.used;
}
