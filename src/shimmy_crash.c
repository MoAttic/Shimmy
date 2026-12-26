/* SPDX-License-Identifier: MIT */
/* Crash report text and bundles. Everything here runs in a healthy process: on the next start,
 * inside the helper, or in tests. The capture path lives in shimmy_crash_posix.c and
 * shimmy_crash_win32.c and shares only the record format defined below. */
#include "shimmy/crash.h"
#include "shimmy/desktop.h"
#include "shimmy_crash_internal.h"
#include "shimmy_fs.h"
#include "shimmy_format.h"

#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifndef SHIMMY_LIBRARY_VERSION
#define SHIMMY_LIBRARY_VERSION "0.0.0"
#endif

static void set_err(char *err, size_t cap, const char *msg)
{
    if (err && cap) {
        shimmy_format_clip(err, cap, "%s", msg);
    }
}

/* ---- names ---- */

const char *shimmy_crash_signal_name(int sig)
{
    /* Linux and Windows CRT numbers for the signals Shimmy captures. */
    switch (sig) {
    case 4:
        return "SIGILL";
    case 6:
        return "SIGABRT";
    case 8:
        return "SIGFPE";
    case 11:
        return "SIGSEGV";
#if defined(__APPLE__) || defined(__FreeBSD__)
    case 10:
        return "SIGBUS";
#else
    case 7:
        return "SIGBUS";
#endif
#if defined(_WIN32)
    case 22:
        return "SIGABRT";
#endif
    default:
        return "UNKNOWN";
    }
}

const char *shimmy_crash_exception_name(uint32_t code)
{
    switch (code) {
    case 0xC0000005u:
        return "EXCEPTION_ACCESS_VIOLATION";
    case 0xC000001Du:
        return "EXCEPTION_ILLEGAL_INSTRUCTION";
    case 0xC0000094u:
        return "EXCEPTION_INT_DIVIDE_BY_ZERO";
    case 0xC00000FDu:
        return "EXCEPTION_STACK_OVERFLOW";
    case 0xC0000096u:
        return "EXCEPTION_PRIV_INSTRUCTION";
    case 0xC0000006u:
        return "EXCEPTION_IN_PAGE_ERROR";
    case 0xC000008Cu:
        return "EXCEPTION_ARRAY_BOUNDS_EXCEEDED";
    case 0xC000008Eu:
        return "EXCEPTION_FLT_DIVIDE_BY_ZERO";
    case 0xC0000409u:
        return "STATUS_STACK_BUFFER_OVERRUN";
    case 0xC0000374u:
        return "STATUS_HEAP_CORRUPTION";
    case 0x80000003u:
        return "EXCEPTION_BREAKPOINT";
    default:
        return "UNKNOWN";
    }
}

/* ---- record header, built once at install ---- */

static size_t append_line(char *out, size_t cap, size_t used, const char *key, const char *value)
{
    if (used >= cap) {
        return used;
    }
    int n = shimmy_format_len(out + used, cap - used, "%s=", key);
    if (n < 0 || (size_t)n >= cap - used) {
        return cap;
    }
    used += (size_t)n;
    for (const char *p = value ? value : ""; *p && used + 2 < cap; ++p) {
        out[used++] = (*p == '\n' || *p == '\r') ? ' ' : *p;
    }
    if (used + 1 >= cap) {
        return cap;
    }
    out[used++] = '\n';
    out[used] = '\0';
    return used;
}

size_t shimmy_crash_build_header(const ShimmyGameDescriptor *desc,
                                 const char *build_commit,
                                 const char *platform,
                                 const char *os,
                                 const char *arch,
                                 const char *executable,
                                 uint64_t pid,
                                 uint64_t module_base,
                                 char *out,
                                 size_t cap)
{
    if (!out || cap == 0) {
        return 0;
    }
    out[0] = '\0';
    char num[32];
    size_t used = 0;
    used = append_line(out, cap, used, "format", SHIMMY_CRASH_RECORD_FORMAT);
    used = append_line(out, cap, used, "game_id", desc && desc->id ? desc->id : "");
    used = append_line(out, cap, used, "title", desc && desc->title ? desc->title : "");
    used = append_line(out, cap, used, "version", desc && desc->version ? desc->version : "");
    if (build_commit && build_commit[0]) {
        used = append_line(out, cap, used, "build_commit", build_commit);
    }
    used = append_line(out, cap, used, "platform", platform);
    used = append_line(out, cap, used, "os", os);
    used = append_line(out, cap, used, "arch", arch);
    used = append_line(out, cap, used, "executable", executable);
    used = append_line(out, cap, used, "shimmy_version", SHIMMY_LIBRARY_VERSION);
    shimmy_format_clip(num, sizeof num, "%" PRIu64, pid);
    used = append_line(out, cap, used, "pid", num);
    if (module_base) {
        shimmy_format_clip(num, sizeof num, "0x%016" PRIx64, module_base);
        used = append_line(out, cap, used, "module_base", num);
    }
    if (used >= cap) {
        out[0] = '\0';
        return 0;
    }
    return used;
}

/* ---- parse ---- */

static void copy_field(char *dst, size_t cap, const char *src, size_t len)
{
    if (len >= cap) {
        len = cap - 1;
    }
    memcpy(dst, src, len);
    dst[len] = '\0';
}

static uint64_t parse_u64(const char *s)
{
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        return (uint64_t)strtoull(s + 2, NULL, 16);
    }
    return (uint64_t)strtoull(s, NULL, 10);
}

static void parse_resolved_value(const char *val, ShimmyCrashResolvedAddr *dst)
{
    memset(dst, 0, sizeof *dst);
    char *end = NULL;
    if (val[0] == '0' && (val[1] == 'x' || val[1] == 'X')) {
        dst->address = (uint64_t)strtoull(val + 2, &end, 16);
    } else {
        dst->address = (uint64_t)strtoull(val, &end, 10);
    }
    if (!end) {
        return;
    }
    while (*end == ' ' || *end == '\t') {
        ++end;
    }
    if (*end == '\0') {
        return;
    }
    const char *plus = strrchr(end, '+');
    if (plus && plus > end) {
        copy_field(dst->module_name, sizeof dst->module_name, end, (size_t)(plus - end));
        dst->module_offset = parse_u64(plus + 1);
        dst->resolved = dst->module_name[0] != '\0';
    }
}

static void parse_register_value(const char *val, ShimmyCrashRegister *dst)
{
    memset(dst, 0, sizeof *dst);
    const char *eq = strchr(val, '=');
    if (!eq || eq == val) {
        return;
    }
    copy_field(dst->name, sizeof dst->name, val, (size_t)(eq - val));
    dst->value = parse_u64(eq + 1);
}

static void parse_module_value(const char *val, ShimmyCrashModule *dst)
{
    memset(dst, 0, sizeof *dst);
    char *end1 = NULL;
    if (val[0] == '0' && (val[1] == 'x' || val[1] == 'X')) {
        dst->base = (uint64_t)strtoull(val + 2, &end1, 16);
    } else {
        dst->base = (uint64_t)strtoull(val, &end1, 10);
    }
    if (!end1 || (*end1 != ' ' && *end1 != '\t')) {
        return;
    }
    while (*end1 == ' ' || *end1 == '\t') {
        ++end1;
    }
    char *end2 = NULL;
    if (end1[0] == '0' && (end1[1] == 'x' || end1[1] == 'X')) {
        dst->size = (uint64_t)strtoull(end1 + 2, &end2, 16);
    } else {
        dst->size = (uint64_t)strtoull(end1, &end2, 10);
    }
    if (!end2 || (*end2 != ' ' && *end2 != '\t')) {
        return;
    }
    while (*end2 == ' ' || *end2 == '\t') {
        ++end2;
    }
    if (*end2 != '\0') {
        copy_field(dst->name, sizeof dst->name, end2, strlen(end2));
    }
}

bool shimmy_crash_parse_record(const char *text, ShimmyCrashRecord *out)
{
    if (!text || !out) {
        return false;
    }
    memset(out, 0, sizeof *out);
    const char *p = text;
    while (*p) {
        const char *eol = strchr(p, '\n');
        size_t len = eol ? (size_t)(eol - p) : strlen(p);
        if (len > 0 && p[len - 1] == '\r') {
            len--;
        }
        const char *eq = memchr(p, '=', len);
        if (eq) {
            size_t klen = (size_t)(eq - p);
            const char *v = eq + 1;
            size_t vlen = len - klen - 1;
            char val[SHIMMY_CRASH_PATH_MAX];
            copy_field(val, sizeof val, v, vlen);
#define KEY_IS(name) (klen == sizeof(name) - 1 && memcmp(p, name, klen) == 0)
            if (KEY_IS("format")) {
                copy_field(out->format, sizeof out->format, v, vlen);
            } else if (KEY_IS("game_id")) {
                copy_field(out->game_id, sizeof out->game_id, v, vlen);
            } else if (KEY_IS("title")) {
                copy_field(out->title, sizeof out->title, v, vlen);
            } else if (KEY_IS("version")) {
                copy_field(out->version, sizeof out->version, v, vlen);
            } else if (KEY_IS("build_commit")) {
                copy_field(out->build_commit, sizeof out->build_commit, v, vlen);
            } else if (KEY_IS("platform")) {
                copy_field(out->platform, sizeof out->platform, v, vlen);
            } else if (KEY_IS("os")) {
                copy_field(out->os, sizeof out->os, v, vlen);
            } else if (KEY_IS("arch")) {
                copy_field(out->arch, sizeof out->arch, v, vlen);
            } else if (KEY_IS("executable")) {
                copy_field(out->executable, sizeof out->executable, v, vlen);
            } else if (KEY_IS("shimmy_version")) {
                copy_field(out->shimmy_version, sizeof out->shimmy_version, v, vlen);
            } else if (KEY_IS("pid")) {
                out->pid = parse_u64(val);
            } else if (KEY_IS("thread_id")) {
                out->thread_id = parse_u64(val);
            } else if (KEY_IS("time_unix")) {
                out->time_unix = (int64_t)strtoll(val, NULL, 10);
            } else if (KEY_IS("signal")) {
                out->signal = (int)strtol(val, NULL, 10);
            } else if (KEY_IS("signal_name")) {
                copy_field(out->signal_name, sizeof out->signal_name, v, vlen);
            } else if (KEY_IS("signal_code")) {
                out->signal_code = (int)strtol(val, NULL, 10);
            } else if (KEY_IS("exception_code")) {
                out->seh_code = (uint32_t)parse_u64(val);
            } else if (KEY_IS("exception_name")) {
                copy_field(out->seh_name, sizeof out->seh_name, v, vlen);
            } else if (KEY_IS("fault_address")) {
                out->fault_address = parse_u64(val);
            } else if (KEY_IS("program_counter")) {
                out->program_counter = parse_u64(val);
                out->has_program_counter = true;
            } else if (KEY_IS("stack_pointer")) {
                out->stack_pointer = parse_u64(val);
                out->has_stack_pointer = true;
            } else if (KEY_IS("module_base")) {
                out->module_base = parse_u64(val);
                out->has_module_base = true;
            } else if (KEY_IS("reg")) {
                if (out->register_count < SHIMMY_CRASH_MAX_REGISTERS) {
                    ShimmyCrashRegister reg;
                    parse_register_value(val, &reg);
                    if (reg.name[0]) {
                        out->registers[out->register_count++] = reg;
                    }
                }
            } else if (KEY_IS("stack_word")) {
                if (out->stack_word_count < SHIMMY_CRASH_MAX_STACK_WORDS) {
                    parse_resolved_value(val, &out->stack_words[out->stack_word_count++]);
                }
            } else if (KEY_IS("backtrace")) {
                if (out->backtrace_count < SHIMMY_CRASH_MAX_BACKTRACE) {
                    parse_resolved_value(val, &out->backtrace[out->backtrace_count++]);
                }
            } else if (KEY_IS("module")) {
                if (out->module_count < SHIMMY_CRASH_MAX_MODULES) {
                    ShimmyCrashModule mod;
                    parse_module_value(val, &mod);
                    if (mod.name[0]) {
                        out->modules[out->module_count++] = mod;
                    }
                }
            }
#undef KEY_IS
        }
        if (!eol) {
            break;
        }
        p = eol + 1;
    }
    return strcmp(out->format, SHIMMY_CRASH_RECORD_FORMAT) == 0;
}

/* ---- format ---- */

static const char *pick(const char *a, const char *b, const char *fallback)
{
    if (a && a[0]) {
        return a;
    }
    if (b && b[0]) {
        return b;
    }
    return fallback;
}

/* A compact time names a folder. The other is for a person. */
static void utc_text(int64_t t, char *out, size_t cap, bool compact)
{
    time_t tt = (time_t)t;
    struct tm tmv;
#if defined(_WIN32)
    if (gmtime_s(&tmv, &tt) != 0) {
#else
    if (!gmtime_r(&tt, &tmv)) {
#endif
        shimmy_format_clip(out, cap, "unknown");
        return;
    }
    size_t length = compact ? strftime(out, cap, "%Y%m%d-%H%M%S", &tmv)
                            : strftime(out, cap, "%Y-%m-%d %H:%M:%S UTC", &tmv);
    if (length == 0) {
        shimmy_format_clip(out, cap, "unknown");
    }
    }

typedef struct {
    char *out;
    size_t cap;
    size_t used;
    bool overflow;
} Writer;

#if defined(__GNUC__)
__attribute__((format(printf, 2, 3)))
#endif
static void wr(Writer *w, const char *fmt, ...)
{
    if (w->overflow) {
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(w->out + w->used, w->cap - w->used, fmt, ap);
    va_end(ap);
    if (n < 0 || (size_t)n >= w->cap - w->used) {
        w->overflow = true;
        return;
    }
    w->used += (size_t)n;
}

size_t shimmy_crash_format_address(const ShimmyCrashResolvedAddr *addr, char *out, size_t out_cap)
{
    if (!addr || !out || out_cap == 0) {
        return 0;
    }
    int n;
    if (addr->resolved && addr->module_name[0]) {
        n = shimmy_format_len(out, out_cap, "0x%016" PRIx64 " (%s+0x%" PRIx64 ")", addr->address, addr->module_name,
                     addr->module_offset);
    } else {
        n = shimmy_format_len(out, out_cap, "0x%016" PRIx64, addr->address);
    }
    if (n < 0 || (size_t)n >= out_cap) {
        out[0] = '\0';
        return 0;
    }
    return (size_t)n;
}

size_t shimmy_crash_format_registers(const ShimmyCrashRegister *regs,
                                     size_t reg_count,
                                     char *out,
                                     size_t out_cap)
{
    if (!out || out_cap == 0) {
        return 0;
    }
    out[0] = '\0';
    if (!regs || reg_count == 0) {
        return 0;
    }
    Writer w = {out, out_cap, 0, false};
    size_t col = 0;
    for (size_t i = 0; i < reg_count; ++i) {
        if (!regs[i].name[0]) {
            continue;
        }
        wr(&w, "  %-6s=0x%016" PRIx64, regs[i].name, regs[i].value);
        col++;
        if (col == 3 || i + 1 == reg_count) {
            wr(&w, "\n");
            col = 0;
        }
    }
    if (w.overflow) {
        out[0] = '\0';
        return 0;
    }
    return w.used;
}

static size_t pointer_stride_for_arch(const char *arch)
{
    if (!arch || !arch[0]) {
        return 8;
    }
    if (strcmp(arch, "x86") == 0 || strcmp(arch, "i386") == 0 || strcmp(arch, "i686") == 0 ||
        strcmp(arch, "arm") == 0 || strcmp(arch, "armeabi-v7a") == 0) {
        return 4;
    }
    return 8;
}

size_t shimmy_crash_format_report(const ShimmyCrashRecord *rec,
                                  const ShimmyGameDescriptor *desc,
                                  const char *log_tail,
                                  char *out,
                                  size_t out_cap)
{
    if (!rec || !out || out_cap == 0) {
        return 0;
    }
    Writer w = {out, out_cap, 0, false};
    out[0] = '\0';
    const char *title = pick(rec->title, desc ? desc->title : NULL, "Game");
    const char *version = pick(rec->version, desc ? desc->version : NULL, "unknown");
    const char *game_id = pick(rec->game_id, desc ? desc->id : NULL, "unknown");
    char when[64];
    utc_text(rec->time_unix, when, sizeof when, false);

    wr(&w, "%s crash report\n\n", title);
    wr(&w, "Game: %s %s (%s)\n", title, version, game_id);
    if (rec->build_commit[0]) {
        wr(&w, "Build commit: %s\n", rec->build_commit);
    }
    wr(&w, "Platform: %s, %s, %s\n", pick(rec->platform, NULL, "unknown"), pick(rec->os, NULL, "unknown"),
       pick(rec->arch, NULL, "unknown"));
    wr(&w, "Time: %s\n", when);
    wr(&w, "Process: %" PRIu64 "%s%s\n", rec->pid, rec->executable[0] ? " " : "", rec->executable);
    if (rec->thread_id) {
        wr(&w, "Thread: %" PRIu64 "\n", rec->thread_id);
    }
    if (rec->seh_code) {
        const char *name = pick(rec->seh_name, shimmy_crash_exception_name(rec->seh_code), "UNKNOWN");
        wr(&w, "Exception: %s (0x%08" PRIX32 ")\n", name, rec->seh_code);
    } else {
        const char *name = pick(rec->signal_name, shimmy_crash_signal_name(rec->signal), "UNKNOWN");
        wr(&w, "Signal: %s (%d), code %d\n", name, rec->signal, rec->signal_code);
    }
    wr(&w, "Fault address: 0x%016" PRIx64 "\n", rec->fault_address);
    if (rec->has_program_counter) {
        ShimmyCrashResolvedAddr pc_res;
        if (rec->module_count > 0 &&
            shimmy_crash_resolve_address(rec->program_counter, rec->modules, rec->module_count, &pc_res)) {
            char pc_buf[256];
            if (shimmy_crash_format_address(&pc_res, pc_buf, sizeof pc_buf) > 0) {
                wr(&w, "Program counter: %s\n", pc_buf);
            } else {
                wr(&w, "Program counter: 0x%016" PRIx64 "\n", rec->program_counter);
            }
        } else {
            wr(&w, "Program counter: 0x%016" PRIx64 "\n", rec->program_counter);
        }
    }
    if (rec->has_stack_pointer) {
        wr(&w, "Stack pointer: 0x%016" PRIx64 "\n", rec->stack_pointer);
    }
    if (rec->has_module_base) {
        wr(&w, "Module base: 0x%016" PRIx64 "\n", rec->module_base);
        if (rec->has_program_counter && rec->program_counter >= rec->module_base) {
            wr(&w, "Program counter offset: 0x%" PRIx64 "\n", rec->program_counter - rec->module_base);
        }
    }
    if (rec->register_count > 0) {
        char reg_buf[4096];
        size_t rn = shimmy_crash_format_registers(rec->registers, rec->register_count, reg_buf, sizeof reg_buf);
        if (rn > 0) {
            wr(&w, "\nRegisters:\n%s", reg_buf);
        }
    }
    if (rec->stack_word_count > 0) {
        size_t stride = pointer_stride_for_arch(rec->arch);
        wr(&w, "\nStack words (from SP):\n");
        for (size_t i = 0; i < rec->stack_word_count; ++i) {
            ShimmyCrashResolvedAddr resolved = rec->stack_words[i];
            if (!resolved.resolved && rec->module_count > 0) {
                shimmy_crash_resolve_address(resolved.address, rec->modules, rec->module_count, &resolved);
            }
            char abuf[256];
            if (shimmy_crash_format_address(&resolved, abuf, sizeof abuf) > 0) {
                wr(&w, "  [SP+0x%02x] %s\n", (unsigned)(i * stride), abuf);
            }
        }
    }
    if (rec->backtrace_count > 0) {
        wr(&w, "\nBacktrace:\n");
        for (size_t i = 0; i < rec->backtrace_count; ++i) {
            ShimmyCrashResolvedAddr resolved = rec->backtrace[i];
            if (!resolved.resolved && rec->module_count > 0) {
                shimmy_crash_resolve_address(resolved.address, rec->modules, rec->module_count, &resolved);
            }
            char abuf[256];
            if (shimmy_crash_format_address(&resolved, abuf, sizeof abuf) > 0) {
                wr(&w, "  #%02u %s\n", (unsigned)i, abuf);
            }
        }
    }
    if (rec->module_count > 0) {
        wr(&w, "\nLoaded modules:\n");
        for (size_t i = 0; i < rec->module_count; ++i) {
            const ShimmyCrashModule *m = &rec->modules[i];
            wr(&w, "  0x%016" PRIx64 " - 0x%016" PRIx64 " (0x%" PRIx64 ") %s\n", m->base, m->base + m->size, m->size,
               m->name);
        }
    }
    if (log_tail && log_tail[0]) {
        size_t len = strlen(log_tail);
        bool ends_nl = log_tail[len - 1] == '\n';
        wr(&w, "\nLog tail:\n%s%s", log_tail, ends_nl ? "" : "\n");
    }
    if (w.overflow) {
        out[0] = '\0';
        return 0;
    }
    return w.used;
}

size_t shimmy_crash_issue_title(const ShimmyCrashRecord *rec, const ShimmyGameDescriptor *desc, char *out, size_t out_cap)
{
    if (!rec || !out || out_cap == 0) {
        return 0;
    }
    const char *what = rec->seh_code
                           ? pick(rec->seh_name, shimmy_crash_exception_name(rec->seh_code), "UNKNOWN")
                           : pick(rec->signal_name, shimmy_crash_signal_name(rec->signal), "UNKNOWN");
    const char *title = pick(rec->title, desc ? desc->title : NULL, "Game");
    const char *version = pick(rec->version, desc ? desc->version : NULL, "");
    int n = shimmy_format_len(out, out_cap, "Crash: %s in %s%s%s", what, title, version[0] ? " " : "", version);
    if (n < 0 || (size_t)n >= out_cap) {
        out[0] = '\0';
        return 0;
    }
    return (size_t)n;
}

static bool url_append_encoded(char *out, size_t cap, size_t *used, const char *s, size_t len)
{
    static const char hex[] = "0123456789ABCDEF";
    for (size_t i = 0; i < len; ++i) {
        unsigned char c = (unsigned char)s[i];
        bool plain = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' ||
                     c == '.' || c == '_' || c == '~';
        if (plain) {
            if (*used + 1 >= cap) {
                return false;
            }
            out[(*used)++] = (char)c;
        } else {
            if (*used + 3 >= cap) {
                return false;
            }
            out[(*used)++] = '%';
            out[(*used)++] = hex[c >> 4];
            out[(*used)++] = hex[c & 15u];
        }
    }
    out[*used] = '\0';
    return true;
}

static bool url_append_raw(char *out, size_t cap, size_t *used, const char *s)
{
    size_t len = strlen(s);
    if (*used + len >= cap) {
        return false;
    }
    memcpy(out + *used, s, len + 1);
    *used += len;
    return true;
}

/* Cuts text at limit bytes on the last line end, never inside a UTF-8 sequence. */
static size_t body_cut(const char *text, size_t limit)
{
    size_t len = strlen(text);
    if (len <= limit) {
        return len;
    }
    size_t cut = limit;
    while (cut > 0 && text[cut - 1] != '\n') {
        --cut;
    }
    if (cut == 0) {
        cut = limit;
        while (cut > 0 && ((unsigned char)text[cut] & 0xC0u) == 0x80u) {
            --cut;
        }
    }
    return cut;
}

bool shimmy_crash_issue_link(const ShimmyGameDescriptor *desc,
                             const ShimmyCrashRecord *rec,
                             const char *report,
                             size_t body_limit,
                             char *out,
                             size_t out_cap)
{
    if (!desc || !desc->issue_url || !desc->issue_url[0] || !rec || !out || out_cap == 0) {
        return false;
    }
    char title[384];
    shimmy_crash_issue_title(rec, desc, title, sizeof title);
    size_t used = 0;
    out[0] = '\0';
    const char *joiner = strchr(desc->issue_url, '?') ? "&" : "?";
    static const char k_more[] = "\n(The full report is in the crash folder. Copy Report puts all of it on the clipboard.)\n";
    if (!url_append_raw(out, out_cap, &used, desc->issue_url) || !url_append_raw(out, out_cap, &used, joiner) ||
        !url_append_raw(out, out_cap, &used, "title=") ||
        !url_append_encoded(out, out_cap, &used, title, strlen(title))) {
        return false;
    }
    if (report && report[0]) {
        size_t cut = body_cut(report, body_limit);
        if (!url_append_raw(out, out_cap, &used, "&body=") || !url_append_encoded(out, out_cap, &used, report, cut)) {
            return false;
        }
        if (cut < strlen(report) && !url_append_encoded(out, out_cap, &used, k_more, sizeof k_more - 1)) {
            return false;
        }
    }
    return true;
}

bool shimmy_crash_bundle_name(const ShimmyCrashRecord *rec, char *out, size_t out_cap)
{
    if (!rec || !out || out_cap == 0) {
        return false;
    }
    char stamp[32];
    utc_text(rec->time_unix, stamp, sizeof stamp, true);
    int n = shimmy_format_len(out, out_cap, "%s-%" PRIu64, stamp, rec->pid);
    return n > 0 && (size_t)n < out_cap;
}

/* ---- collect ---- */

typedef struct {
    const ShimmyCrashConfig *cfg;
    ShimmyCrashBundle *newest;
    bool have_newest;
    int count;
    char *err;
    size_t err_cap;
} CollectState;

static bool ends_with(const char *s, const char *suffix)
{
    size_t a = strlen(s);
    size_t b = strlen(suffix);
    return a >= b && memcmp(s + a - b, suffix, b) == 0;
}

static bool make_bundle_dir(const char *crash_dir, const char *base, char *out, size_t cap)
{
    for (int i = 0; i < 100; ++i) {
        char name[160];
        bool named = i == 0 ? shimmy_format(name, sizeof name, "%s", base)
                            : shimmy_format(name, sizeof name, "%s-%d", base, i + 1);
        if (!named || !shimmy_fs_join(out, cap, crash_dir, name)) {
            return false;
        }
        if (!shimmy_fs_exists(out)) {
            return shimmy_desktop_mkdir_p(out, NULL, 0);
        }
    }
    return false;
}

static bool bundle_one(CollectState *st, const char *pending_path)
{
    static char raw[32768];
    static char log_tail[SHIMMY_CRASH_LOG_TAIL_MAX];
    static char report[SHIMMY_CRASH_REPORT_MAX + SHIMMY_CRASH_LOG_TAIL_MAX];
    if (shimmy_fs_read_text(pending_path, raw, sizeof raw) < 0) {
        return false;
    }
    ShimmyCrashBundle b;
    memset(&b, 0, sizeof b);
    if (!shimmy_crash_parse_record(raw, &b.record)) {
        /* A torn or foreign record is kept beside the bundles for inspection, never shown. */
        char bad[SHIMMY_CRASH_PATH_MAX + 16];
        if (shimmy_format(bad, sizeof bad, "%s.unreadable", pending_path)) {
            shimmy_fs_rename(pending_path, bad);
        }
        return false;
    }
    char name[128];
    if (!shimmy_crash_bundle_name(&b.record, name, sizeof name) ||
        !make_bundle_dir(st->cfg->crash_dir, name, b.dir, sizeof b.dir)) {
        set_err(st->err, st->err_cap, "crash: cannot create the bundle folder");
        return false;
    }
    log_tail[0] = '\0';
    if (st->cfg->log_path && st->cfg->log_path[0] &&
        shimmy_fs_read_tail(st->cfg->log_path, log_tail, sizeof log_tail) > 0) {
        char log_out[SHIMMY_CRASH_PATH_MAX];
        if (shimmy_fs_join(log_out, sizeof log_out, b.dir, SHIMMY_CRASH_LOG_FILE)) {
            shimmy_fs_write(log_out, log_tail, strlen(log_tail), NULL, 0);
        }
    }
    /* The dialog body carries only the last lines of the log. The whole tail stays in its file. */
    const char *tail_for_report = log_tail;
    size_t tail_len = strlen(log_tail);
    if (tail_len > 4096) {
        tail_for_report = log_tail + tail_len - 4096;
        const char *nl = strchr(tail_for_report, '\n');
        if (nl && nl[1]) {
            tail_for_report = nl + 1;
        }
    }
    size_t rlen = shimmy_crash_format_report(&b.record, st->cfg->desc, tail_for_report, report, sizeof report);
    if (rlen == 0) {
        set_err(st->err, st->err_cap, "crash: the report does not fit");
        return false;
    }
    if (!shimmy_fs_join(b.report_path, sizeof b.report_path, b.dir, SHIMMY_CRASH_REPORT_FILE) ||
        !shimmy_fs_write(b.report_path, report, rlen, st->err, st->err_cap)) {
        return false;
    }
    char raw_out[SHIMMY_CRASH_PATH_MAX];
    if (!shimmy_fs_join(raw_out, sizeof raw_out, b.dir, SHIMMY_CRASH_RAW_FILE) ||
        !shimmy_fs_rename(pending_path, raw_out)) {
        /* The record must never show twice, so a record that cannot move is removed. */
        shimmy_fs_write(raw_out, raw, strlen(raw), NULL, 0);
        shimmy_fs_remove_file(pending_path);
    }
    st->count++;
    if (!st->have_newest || b.record.time_unix >= st->newest->record.time_unix) {
        *st->newest = b;
        st->have_newest = true;
    }
    return true;
}

static bool collect_entry(const char *name, bool is_dir, void *userdata)
{
    CollectState *st = (CollectState *)userdata;
    if (is_dir || strncmp(name, SHIMMY_CRASH_PENDING_PREFIX, strlen(SHIMMY_CRASH_PENDING_PREFIX)) != 0 ||
        !ends_with(name, SHIMMY_CRASH_PENDING_SUFFIX)) {
        return true;
    }
    char path[SHIMMY_CRASH_PATH_MAX];
    if (!shimmy_fs_join(path, sizeof path, st->cfg->crash_dir, name)) {
        return true;
    }
    /* The record this process may write itself is never collected. */
    const char *own = shimmy_crash_pending_path();
    if (own && own[0] && strcmp(own, path) == 0) {
        return true;
    }
    bundle_one(st, path);
    return true;
}

int shimmy_crash_collect_pending(const ShimmyCrashConfig *cfg, ShimmyCrashBundle *newest, char *err, size_t err_cap)
{
    if (!cfg || !cfg->crash_dir || !cfg->crash_dir[0] || !newest) {
        set_err(err, err_cap, "crash: missing crash folder");
        return 0;
    }
    memset(newest, 0, sizeof *newest);
    CollectState st = {cfg, newest, false, 0, err, err_cap};
    if (!shimmy_fs_is_dir(cfg->crash_dir)) {
        return 0;
    }
    shimmy_fs_list(cfg->crash_dir, collect_entry, &st);
    return st.count;
}

int shimmy_crash_check_pending(const ShimmyCrashConfig *cfg)
{
    ShimmyCrashBundle newest;
    char err[512];
    err[0] = '\0';
    int n = shimmy_crash_collect_pending(cfg, &newest, err, sizeof err);
    if (n <= 0) {
        if (err[0]) {
            (void)fprintf(stderr, "%s\n", err);
        }
        return n;
    }
    (void)fprintf(stderr, "%s crashed. The report is in %s\n",
                  pick(newest.record.title, cfg->desc ? cfg->desc->title : NULL, "The game"), newest.dir);
    if (!cfg->headless) {
        shimmy_crash_show_report(cfg->desc, &newest);
    }
    return n;
}
