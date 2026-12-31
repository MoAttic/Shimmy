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
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifndef SHIMMY_LIBRARY_VERSION
#define SHIMMY_LIBRARY_VERSION "0.0.0"
#endif

/** Linux and Windows CRT numbers for the signals Shimmy captures. */
enum {
    SIGNAL_ILL = 4,
    SIGNAL_TRAP = 5,
    SIGNAL_ABRT = 6,
    SIGNAL_BUS = 7,
    SIGNAL_FPE = 8,
    SIGNAL_BUS_BSD = 10,
    SIGNAL_SEGV = 11,
    SIGNAL_ABRT_WINDOWS = 22
};

/* Windows structured exception codes. */
#define SEH_ACCESS_VIOLATION 0xC0000005u
#define SEH_ILLEGAL_INSTRUCTION 0xC000001Du
#define SEH_INT_DIVIDE_BY_ZERO 0xC0000094u
#define SEH_STACK_OVERFLOW 0xC00000FDu
#define SEH_PRIV_INSTRUCTION 0xC0000096u
#define SEH_IN_PAGE_ERROR 0xC0000006u
#define SEH_ARRAY_BOUNDS_EXCEEDED 0xC000008Cu
#define SEH_FLT_DIVIDE_BY_ZERO 0xC000008Eu
#define SEH_STACK_BUFFER_OVERRUN 0xC0000409u
#define SEH_HEAP_CORRUPTION 0xC0000374u
#define SEH_BREAKPOINT 0x80000003u

#define HEX64 "0x%016" PRIx64

/** Buffer sizes and limits of this file. */
enum {
    NUMBER_BYTES = 32,
    DECIMAL = 10,
    HEXADECIMAL = 16,
    HEX_PREFIX_BYTES = 2,
    REGISTERS_PER_LINE = 3,
    POINTER_BYTES_32 = 4,
    POINTER_BYTES_64 = 8,
    WHEN_BYTES = 64,
    ADDRESS_BYTES = 256,
    REGISTER_TEXT_BYTES = 4096,
    ISSUE_TITLE_BYTES = 384,
    ESCAPE_BYTES = 3,
    NIBBLE_BITS = 4,
    BUNDLE_TRIES = 100,
    BUNDLE_DIR_BYTES = 160,
    RAW_RECORD_BYTES = 32768,
    STAMP_DATE_DIGITS = 8,
    STAMP_TIME_DIGITS = 6,
    BUNDLE_NAME_BYTES = 128,
    REPORT_LOG_BYTES = 4096,
    CAUSE_BYTES = 512
};

static const unsigned LOW_NIBBLE = 15u;
static const unsigned UTF8_TAIL_MASK = 0xC0u;
static const unsigned UTF8_TAIL_MARK = 0x80u;

static const char k_signal_unknown[] = "UNKNOWN";
static const char k_unknown[] = "unknown";
static const char k_unreadable_suffix[] = ".unreadable";

/** Copies a cause into err when the caller gave a buffer. */
static void set_err(char *err, size_t cap, const char *msg)
{
    if (err && cap) {
        shimmy_format_clip(err, cap, "%s", msg);
    }
}

/* ---- names ---- */

const char *shimmy_crash_signal_name(int sig)
{
    switch (sig) {
    case SIGNAL_ILL:
        return "SIGILL";
    case SIGNAL_TRAP:
        return "SIGTRAP";
    case SIGNAL_ABRT:
        return "SIGABRT";
    case SIGNAL_FPE:
        return "SIGFPE";
    case SIGNAL_SEGV:
        return "SIGSEGV";
#if defined(__APPLE__) || defined(__FreeBSD__)
    case SIGNAL_BUS_BSD:
        return "SIGBUS";
#else
    case SIGNAL_BUS:
        return "SIGBUS";
#endif
#if defined(_WIN32)
    case SIGNAL_ABRT_WINDOWS:
        return "SIGABRT";
#endif
    default:
        return k_signal_unknown;
    }
}

const char *shimmy_crash_exception_name(uint32_t code)
{
    switch (code) {
    case SEH_ACCESS_VIOLATION:
        return "EXCEPTION_ACCESS_VIOLATION";
    case SEH_ILLEGAL_INSTRUCTION:
        return "EXCEPTION_ILLEGAL_INSTRUCTION";
    case SEH_INT_DIVIDE_BY_ZERO:
        return "EXCEPTION_INT_DIVIDE_BY_ZERO";
    case SEH_STACK_OVERFLOW:
        return "EXCEPTION_STACK_OVERFLOW";
    case SEH_PRIV_INSTRUCTION:
        return "EXCEPTION_PRIV_INSTRUCTION";
    case SEH_IN_PAGE_ERROR:
        return "EXCEPTION_IN_PAGE_ERROR";
    case SEH_ARRAY_BOUNDS_EXCEEDED:
        return "EXCEPTION_ARRAY_BOUNDS_EXCEEDED";
    case SEH_FLT_DIVIDE_BY_ZERO:
        return "EXCEPTION_FLT_DIVIDE_BY_ZERO";
    case SEH_STACK_BUFFER_OVERRUN:
        return "STATUS_STACK_BUFFER_OVERRUN";
    case SEH_HEAP_CORRUPTION:
        return "STATUS_HEAP_CORRUPTION";
    case SEH_BREAKPOINT:
        return "EXCEPTION_BREAKPOINT";
    default:
        return k_signal_unknown;
    }
}

/* ---- record header, built once at install ---- */

/** Appends one key=value line, with line breaks in the value blanked. Answers cap when it did not fit. */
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

/** Answers text, or an empty string for NULL. */
static const char *or_empty(const char *text)
{
    return text ? text : "";
}

size_t shimmy_crash_build_header(const ShimmyCrashHeader *info, char *out, size_t cap)
{
    if (!out || cap == 0) {
        return 0;
    }
    out[0] = '\0';
    const ShimmyGameDescriptor *desc = info->desc;
    const char *id = desc ? or_empty(desc->id) : "";
    const char *title = desc ? or_empty(desc->title) : "";
    const char *version = desc ? or_empty(desc->version) : "";
    char num[NUMBER_BYTES];
    size_t used = 0;
    used = append_line(out, cap, used, "format", SHIMMY_CRASH_RECORD_FORMAT);
    used = append_line(out, cap, used, "game_id", id);
    used = append_line(out, cap, used, "title", title);
    used = append_line(out, cap, used, "version", version);
    if (info->build_commit && info->build_commit[0]) {
        used = append_line(out, cap, used, "build_commit", info->build_commit);
    }
    used = append_line(out, cap, used, "platform", info->platform);
    used = append_line(out, cap, used, "os", info->os);
    used = append_line(out, cap, used, "arch", info->arch);
    used = append_line(out, cap, used, "executable", info->executable);
    used = append_line(out, cap, used, "shimmy_version", SHIMMY_LIBRARY_VERSION);
    shimmy_format_clip(num, sizeof num, "%" PRIu64, info->pid);
    used = append_line(out, cap, used, "pid", num);
    if (info->module_base) {
        shimmy_format_clip(num, sizeof num, HEX64, info->module_base);
        used = append_line(out, cap, used, "module_base", num);
    }
    if (used >= cap) {
        out[0] = '\0';
        return 0;
    }
    return used;
}

/* ---- parse ---- */

/** Copies len bytes of src into dst, cut to fit, and ends them with a NUL. */
static void copy_field(char *dst, size_t cap, const char *src, size_t len)
{
    if (len >= cap) {
        len = cap - 1;
    }
    memcpy(dst, src, len);
    dst[len] = '\0';
}

/** Reads a number that is hexadecimal after "0x" and decimal otherwise. */
static uint64_t parse_number(const char *s, char **end)
{
    bool marker = s[1] == 'x' || s[1] == 'X';
    bool hex = s[0] == '0' && marker;
    if (hex) {
        return (uint64_t)strtoull(s + HEX_PREFIX_BYTES, end, HEXADECIMAL);
    }
    return (uint64_t)strtoull(s, end, DECIMAL);
}

/** Tells whether c separates two parts of a value. */
static bool is_blank(char c)
{
    return c == ' ' || c == '\t';
}

/** Answers the first character of s that is not a space or a tab. */
static const char *skip_blanks(const char *s)
{
    while (is_blank(*s)) {
        ++s;
    }
    return s;
}

/** Reads "address module+offset". The module part may be missing. */
static void parse_resolved_value(const char *val, ShimmyCrashResolvedAddr *dst)
{
    memset(dst, 0, sizeof *dst);
    char *end = NULL;
    dst->address = parse_number(val, &end);
    if (!end) {
        return;
    }
    const char *rest = skip_blanks(end);
    if (*rest == '\0') {
        return;
    }
    const char *plus = strrchr(rest, '+');
    if (plus && plus > rest) {
        copy_field(dst->module_name, sizeof dst->module_name, rest, (size_t)(plus - rest));
        dst->module_offset = parse_number(plus + 1, NULL);
        dst->resolved = dst->module_name[0] != '\0';
    }
}

/** Reads "name=value" of one register. */
static void parse_register_value(const char *val, ShimmyCrashRegister *dst)
{
    memset(dst, 0, sizeof *dst);
    const char *eq = strchr(val, '=');
    if (!eq || eq == val) {
        return;
    }
    copy_field(dst->name, sizeof dst->name, val, (size_t)(eq - val));
    dst->value = parse_number(eq + 1, NULL);
}

/** Reads "base size name" of one module. */
static void parse_module_value(const char *val, ShimmyCrashModule *dst)
{
    memset(dst, 0, sizeof *dst);
    char *end1 = NULL;
    dst->base = parse_number(val, &end1);
    if (!end1 || !is_blank(*end1)) {
        return;
    }
    char *end2 = NULL;
    dst->size = parse_number(skip_blanks(end1), &end2);
    if (!end2 || !is_blank(*end2)) {
        return;
    }
    const char *name = skip_blanks(end2);
    if (*name != '\0') {
        copy_field(dst->name, sizeof dst->name, name, strlen(name));
    }
}

/** One key=value line. text is the value cut to fit a path, raw is the whole value. */
typedef struct {
    const char *key;
    size_t key_len;
    const char *raw;
    size_t raw_len;
    const char *text;
} Line;

/** Tells whether the key of a line is name. */
static bool key_is(const Line *line, const char *name)
{
    return line->key_len == strlen(name) && memcmp(line->key, name, line->key_len) == 0;
}

/** A record field that holds the value as text. */
typedef struct {
    const char *key;
    size_t offset;
    size_t cap;
} TextKey;

#define TEXT_KEY(name, field) {name, offsetof(ShimmyCrashRecord, field), sizeof(((ShimmyCrashRecord *)0)->field)}

/** Stores a line that names a text field. */
static bool parse_text_key(const Line *line, ShimmyCrashRecord *out)
{
    static const TextKey keys[] = {
        TEXT_KEY("format", format),
        TEXT_KEY("game_id", game_id),
        TEXT_KEY("title", title),
        TEXT_KEY("version", version),
        TEXT_KEY("build_commit", build_commit),
        TEXT_KEY("platform", platform),
        TEXT_KEY("os", os),
        TEXT_KEY("arch", arch),
        TEXT_KEY("executable", executable),
        TEXT_KEY("shimmy_version", shimmy_version),
        TEXT_KEY("signal_name", signal_name),
        TEXT_KEY("exception_name", seh_name),
    };
    for (size_t i = 0; i < sizeof keys / sizeof keys[0]; ++i) {
        if (key_is(line, keys[i].key)) {
            copy_field((char *)out + keys[i].offset, keys[i].cap, line->raw, line->raw_len);
            return true;
        }
    }
    return false;
}

/** Stores a line that names an address the report marks as present. */
static bool parse_marked_address(const Line *line, ShimmyCrashRecord *out)
{
    if (key_is(line, "program_counter")) {
        out->program_counter = parse_number(line->text, NULL);
        out->has_program_counter = true;
    } else if (key_is(line, "stack_pointer")) {
        out->stack_pointer = parse_number(line->text, NULL);
        out->has_stack_pointer = true;
    } else if (key_is(line, "module_base")) {
        out->module_base = parse_number(line->text, NULL);
        out->has_module_base = true;
    } else {
        return false;
    }
    return true;
}

/** Stores a line that names a number field. */
static bool parse_number_key(const Line *line, ShimmyCrashRecord *out)
{
    if (key_is(line, "pid")) {
        out->pid = parse_number(line->text, NULL);
    } else if (key_is(line, "thread_id")) {
        out->thread_id = parse_number(line->text, NULL);
    } else if (key_is(line, "time_unix")) {
        out->time_unix = (int64_t)strtoll(line->text, NULL, DECIMAL);
    } else if (key_is(line, "signal")) {
        out->signal = (int)strtol(line->text, NULL, DECIMAL);
    } else if (key_is(line, "signal_code")) {
        out->signal_code = (int)strtol(line->text, NULL, DECIMAL);
    } else if (key_is(line, "exception_code")) {
        out->seh_code = (uint32_t)parse_number(line->text, NULL);
    } else if (key_is(line, "fault_address")) {
        out->fault_address = parse_number(line->text, NULL);
    } else {
        return parse_marked_address(line, out);
    }
    return true;
}

/** Appends a register line that names its register, while there is room. */
static void add_register(const char *val, ShimmyCrashRecord *out)
{
    if (out->register_count >= SHIMMY_CRASH_MAX_REGISTERS) {
        return;
    }
    ShimmyCrashRegister reg;
    parse_register_value(val, &reg);
    if (reg.name[0]) {
        out->registers[out->register_count++] = reg;
    }
}

/** Appends a module line that names its module, while there is room. */
static void add_module(const char *val, ShimmyCrashRecord *out)
{
    if (out->module_count >= SHIMMY_CRASH_MAX_MODULES) {
        return;
    }
    ShimmyCrashModule mod;
    parse_module_value(val, &mod);
    if (mod.name[0]) {
        out->modules[out->module_count++] = mod;
    }
}

/** Stores a line that adds to a list. */
static void parse_list_key(const Line *line, ShimmyCrashRecord *out)
{
    if (key_is(line, "reg")) {
        add_register(line->text, out);
    } else if (key_is(line, "stack_word")) {
        if (out->stack_word_count < SHIMMY_CRASH_MAX_STACK_WORDS) {
            parse_resolved_value(line->text, &out->stack_words[out->stack_word_count++]);
        }
    } else if (key_is(line, "backtrace")) {
        if (out->backtrace_count < SHIMMY_CRASH_MAX_BACKTRACE) {
            parse_resolved_value(line->text, &out->backtrace[out->backtrace_count++]);
        }
    } else if (key_is(line, "module")) {
        add_module(line->text, out);
    }
}

/** Stores one line of len bytes. A line without "=" says nothing. */
static void parse_line(const char *p, size_t len, ShimmyCrashRecord *out)
{
    const char *eq = memchr(p, '=', len);
    if (!eq) {
        return;
    }
    size_t klen = (size_t)(eq - p);
    Line line = {p, klen, eq + 1, len - klen - 1, NULL};
    char val[SHIMMY_CRASH_PATH_MAX];
    copy_field(val, sizeof val, line.raw, line.raw_len);
    line.text = val;
    if (!parse_text_key(&line, out) && !parse_number_key(&line, out)) {
        parse_list_key(&line, out);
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
        parse_line(p, len, out);
        if (!eol) {
            break;
        }
        p = eol + 1;
    }
    return strcmp(out->format, SHIMMY_CRASH_RECORD_FORMAT) == 0;
}

/* ---- format ---- */

/** Answers the first of a and b that holds text, or fallback. */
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

/** Splits a time into its UTC calendar fields. */
static bool utc_fields(int64_t t, struct tm *out)
{
    time_t tt = (time_t)t;
#if defined(_WIN32)
    return gmtime_s(out, &tt) == 0;
#else
    return gmtime_r(&tt, out) != NULL;
#endif
}

/** Writes a UTC time. A compact time names a folder. The other is for a person. */
static void utc_text(int64_t t, char *out, size_t cap, bool compact)
{
    struct tm tmv;
    if (!utc_fields(t, &tmv)) {
        shimmy_format_clip(out, cap, "%s", k_unknown);
        return;
    }
    size_t length = compact ? strftime(out, cap, "%Y%m%d-%H%M%S", &tmv)
                            : strftime(out, cap, "%Y-%m-%d %H:%M:%S UTC", &tmv);
    if (length == 0) {
        shimmy_format_clip(out, cap, "%s", k_unknown);
    }
}

/** Text written into a fixed buffer, which remembers that something did not fit. */
typedef struct {
    char *out;
    size_t cap;
    size_t used;
    bool overflow;
} Writer;

#if defined(__GNUC__)
/** Lets the compiler check the format of every appended line. */
static void wr(Writer *w, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
#endif

/** Appends formatted text. */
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

/** Answers the length written, or 0 with out emptied when the text did not fit. */
static size_t wr_finish(const Writer *w)
{
    if (w->overflow) {
        w->out[0] = '\0';
        return 0;
    }
    return w->used;
}

/** Answers n as a length, or 0 with out emptied when the text did not fit. */
static size_t fitted_length(int n, char *out, size_t out_cap)
{
    if (n < 0 || (size_t)n >= out_cap) {
        out[0] = '\0';
        return 0;
    }
    return (size_t)n;
}

size_t shimmy_crash_format_address(const ShimmyCrashResolvedAddr *addr, char *out, size_t out_cap)
{
    if (!addr || !out || out_cap == 0) {
        return 0;
    }
    int n;
    if (addr->resolved && addr->module_name[0]) {
        n = shimmy_format_len(out, out_cap, HEX64 " (%s+0x%" PRIx64 ")", addr->address, addr->module_name,
                              addr->module_offset);
    } else {
        n = shimmy_format_len(out, out_cap, HEX64, addr->address);
    }
    return fitted_length(n, out, out_cap);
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
        if (col == REGISTERS_PER_LINE || i + 1 == reg_count) {
            wr(&w, "\n");
            col = 0;
        }
    }
    return wr_finish(&w);
}

/** Answers the width of a stack word on the processor a record names. */
static size_t pointer_stride_for_arch(const char *arch)
{
    static const char *const narrow[] = {"x86", "i386", "i686", "arm", "armeabi-v7a"};
    if (!arch || !arch[0]) {
        return POINTER_BYTES_64;
    }
    for (size_t i = 0; i < sizeof narrow / sizeof narrow[0]; ++i) {
        if (strcmp(arch, narrow[i]) == 0) {
            return POINTER_BYTES_32;
        }
    }
    return POINTER_BYTES_64;
}

/** Writes who crashed, where and when. */
static void write_heading(Writer *w, const ShimmyCrashRecord *rec, const ShimmyGameDescriptor *desc)
{
    const char *title = pick(rec->title, desc ? desc->title : NULL, "Game");
    const char *version = pick(rec->version, desc ? desc->version : NULL, k_unknown);
    const char *game_id = pick(rec->game_id, desc ? desc->id : NULL, k_unknown);
    char when[WHEN_BYTES];
    utc_text(rec->time_unix, when, sizeof when, false);

    wr(w, "%s crash report\n\n", title);
    wr(w, "Game: %s %s (%s)\n", title, version, game_id);
    if (rec->build_commit[0]) {
        wr(w, "Build commit: %s\n", rec->build_commit);
    }
    wr(w, "Platform: %s, %s, %s\n", pick(rec->platform, NULL, k_unknown), pick(rec->os, NULL, k_unknown),
       pick(rec->arch, NULL, k_unknown));
    wr(w, "Time: %s\n", when);
    wr(w, "Process: %" PRIu64 "%s%s\n", rec->pid, rec->executable[0] ? " " : "", rec->executable);
    if (rec->thread_id) {
        wr(w, "Thread: %" PRIu64 "\n", rec->thread_id);
    }
}

/** Answers the name of the exception or signal that ended the process. */
static const char *fault_name(const ShimmyCrashRecord *rec)
{
    if (rec->seh_code) {
        return pick(rec->seh_name, shimmy_crash_exception_name(rec->seh_code), k_signal_unknown);
    }
    return pick(rec->signal_name, shimmy_crash_signal_name(rec->signal), k_signal_unknown);
}

/** Writes the program counter, as module and offset when a module holds it. */
static void write_program_counter(Writer *w, const ShimmyCrashRecord *rec)
{
    ShimmyCrashResolvedAddr pc_res;
    char pc_buf[ADDRESS_BYTES];
    bool named = rec->module_count > 0 &&
                 shimmy_crash_resolve_address(rec->program_counter, rec->modules, rec->module_count, &pc_res);
    if (named && shimmy_crash_format_address(&pc_res, pc_buf, sizeof pc_buf) > 0) {
        wr(w, "Program counter: %s\n", pc_buf);
    } else {
        wr(w, "Program counter: " HEX64 "\n", rec->program_counter);
    }
}

/** Writes the cause of the crash and the addresses it happened at. */
static void write_fault(Writer *w, const ShimmyCrashRecord *rec)
{
    if (rec->seh_code) {
        wr(w, "Exception: %s (0x%08" PRIX32 ")\n", fault_name(rec), rec->seh_code);
    } else {
        wr(w, "Signal: %s (%d), code %d\n", fault_name(rec), rec->signal, rec->signal_code);
    }
    wr(w, "Fault address: " HEX64 "\n", rec->fault_address);
    if (rec->has_program_counter) {
        write_program_counter(w, rec);
    }
    if (rec->has_stack_pointer) {
        wr(w, "Stack pointer: " HEX64 "\n", rec->stack_pointer);
    }
    if (rec->has_module_base) {
        wr(w, "Module base: " HEX64 "\n", rec->module_base);
        if (rec->has_program_counter && rec->program_counter >= rec->module_base) {
            wr(w, "Program counter offset: 0x%" PRIx64 "\n", rec->program_counter - rec->module_base);
        }
    }
}

/** Writes the register snapshot. */
static void write_registers(Writer *w, const ShimmyCrashRecord *rec)
{
    if (rec->register_count == 0) {
        return;
    }
    char reg_buf[REGISTER_TEXT_BYTES];
    size_t rn = shimmy_crash_format_registers(rec->registers, rec->register_count, reg_buf, sizeof reg_buf);
    if (rn > 0) {
        wr(w, "\nRegisters:\n%s", reg_buf);
    }
}

/** Formats a recorded address, resolved against the modules when it was not already. */
static bool resolved_text(const ShimmyCrashRecord *rec, ShimmyCrashResolvedAddr addr, char *out, size_t cap)
{
    if (!addr.resolved && rec->module_count > 0) {
        shimmy_crash_resolve_address(addr.address, rec->modules, rec->module_count, &addr);
    }
    return shimmy_crash_format_address(&addr, out, cap) > 0;
}

/** Writes the stack words and the backtrace. */
static void write_stack(Writer *w, const ShimmyCrashRecord *rec)
{
    char abuf[ADDRESS_BYTES];
    if (rec->stack_word_count > 0) {
        size_t stride = pointer_stride_for_arch(rec->arch);
        wr(w, "\nStack words (from SP):\n");
        for (size_t i = 0; i < rec->stack_word_count; ++i) {
            if (resolved_text(rec, rec->stack_words[i], abuf, sizeof abuf)) {
                wr(w, "  [SP+0x%02x] %s\n", (unsigned)(i * stride), abuf);
            }
        }
    }
    if (rec->backtrace_count > 0) {
        wr(w, "\nBacktrace:\n");
        for (size_t i = 0; i < rec->backtrace_count; ++i) {
            if (resolved_text(rec, rec->backtrace[i], abuf, sizeof abuf)) {
                wr(w, "  #%02u %s\n", (unsigned)i, abuf);
            }
        }
    }
}

/** Writes the loaded modules and the end of the game log. */
static void write_modules_and_log(Writer *w, const ShimmyCrashRecord *rec, const char *log_tail)
{
    if (rec->module_count > 0) {
        wr(w, "\nLoaded modules:\n");
        for (size_t i = 0; i < rec->module_count; ++i) {
            const ShimmyCrashModule *m = &rec->modules[i];
            wr(w, "  " HEX64 " - " HEX64 " (0x%" PRIx64 ") %s\n", m->base, m->base + m->size, m->size, m->name);
        }
    }
    if (log_tail && log_tail[0]) {
        size_t len = strlen(log_tail);
        bool ends_nl = log_tail[len - 1] == '\n';
        wr(w, "\nLog tail:\n%s%s", log_tail, ends_nl ? "" : "\n");
    }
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
    write_heading(&w, rec, desc);
    write_fault(&w, rec);
    write_registers(&w, rec);
    write_stack(&w, rec);
    write_modules_and_log(&w, rec, log_tail);
    return wr_finish(&w);
}

size_t shimmy_crash_issue_title(const ShimmyCrashRecord *rec, const ShimmyGameDescriptor *desc, char *out, size_t out_cap)
{
    if (!rec || !out || out_cap == 0) {
        return 0;
    }
    const char *what = fault_name(rec);
    const char *title = pick(rec->title, desc ? desc->title : NULL, "Game");
    const char *version = pick(rec->version, desc ? desc->version : NULL, "");
    int n = shimmy_format_len(out, out_cap, "Crash: %s in %s%s%s", what, title, version[0] ? " " : "", version);
    return fitted_length(n, out, out_cap);
}

/** A link being built in a fixed buffer. */
typedef struct {
    char *out;
    size_t cap;
    size_t used;
} Url;

/** Tells whether a byte goes into a query as it is. */
static bool url_plain(unsigned char c)
{
    bool upper = c >= 'A' && c <= 'Z';
    bool lower = c >= 'a' && c <= 'z';
    bool digit = c >= '0' && c <= '9';
    bool mark = c == '-' || c == '.' || c == '_';
    bool word = upper || lower || digit;
    return word || mark || c == '~';
}

/** Appends len bytes of s percent encoded. */
static bool url_append_encoded(Url *url, const char *s, size_t len)
{
    static const char hex[] = "0123456789ABCDEF";
    for (size_t i = 0; i < len; ++i) {
        unsigned char c = (unsigned char)s[i];
        if (url_plain(c)) {
            if (url->used + 1 >= url->cap) {
                return false;
            }
            url->out[url->used++] = (char)c;
        } else {
            if (url->used + ESCAPE_BYTES >= url->cap) {
                return false;
            }
            url->out[url->used++] = '%';
            url->out[url->used++] = hex[(unsigned)c >> (unsigned)NIBBLE_BITS];
            url->out[url->used++] = hex[c & LOW_NIBBLE];
        }
    }
    url->out[url->used] = '\0';
    return true;
}

/** Appends s as it is. */
static bool url_append_raw(Url *url, const char *s)
{
    size_t len = strlen(s);
    if (url->used + len >= url->cap) {
        return false;
    }
    memcpy(url->out + url->used, s, len + 1);
    url->used += len;
    return true;
}

/** Cuts text at limit bytes on the last line end, never inside a UTF-8 sequence. */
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
        while (cut > 0 && ((unsigned char)text[cut] & UTF8_TAIL_MASK) == UTF8_TAIL_MARK) {
            --cut;
        }
    }
    return cut;
}

/** Appends the body parameter: the report, cut at limit, with a note when it was cut. */
static bool url_append_body(Url *url, const char *report, size_t limit)
{
    static const char k_more[] = "\n(The full report is in the crash folder. Copy Report puts all of it on the clipboard.)\n";
    size_t cut = body_cut(report, limit);
    if (!url_append_raw(url, "&body=") || !url_append_encoded(url, report, cut)) {
        return false;
    }
    return cut >= strlen(report) || url_append_encoded(url, k_more, sizeof k_more - 1);
}

bool shimmy_crash_issue_link(const ShimmyGameDescriptor *desc,
                             const ShimmyCrashRecord *rec,
                             const char *report,
                             size_t body_limit,
                             char *out,
                             size_t out_cap)
{
    bool has_url = desc && desc->issue_url && desc->issue_url[0];
    bool has_out = out && out_cap != 0;
    if (!has_url || !rec || !has_out) {
        return false;
    }
    char title[ISSUE_TITLE_BYTES];
    shimmy_crash_issue_title(rec, desc, title, sizeof title);
    Url url = {out, out_cap, 0};
    out[0] = '\0';
    const char *joiner = strchr(desc->issue_url, '?') ? "&" : "?";
    bool ok = url_append_raw(&url, desc->issue_url) && url_append_raw(&url, joiner);
    ok = ok && url_append_raw(&url, "title=") && url_append_encoded(&url, title, strlen(title));
    if (!ok) {
        return false;
    }
    if (report && report[0]) {
        return url_append_body(&url, report, body_limit);
    }
    return true;
}

bool shimmy_crash_bundle_name(const ShimmyCrashRecord *rec, char *out, size_t out_cap)
{
    if (!rec || !out || out_cap == 0) {
        return false;
    }
    char stamp[NUMBER_BYTES];
    utc_text(rec->time_unix, stamp, sizeof stamp, true);
    int n = shimmy_format_len(out, out_cap, "%s-%" PRIu64, stamp, rec->pid);
    return n > 0 && (size_t)n < out_cap;
}

/* ---- collect ---- */

/** What one pass over the crash folder found. */
typedef struct {
    const ShimmyCrashConfig *cfg;
    ShimmyCrashBundle *newest;
    bool have_newest;
    int count;
    char *err;
    size_t err_cap;
} CollectState;

/** Tells whether s ends with suffix. */
static bool ends_with(const char *s, const char *suffix)
{
    size_t a = strlen(s);
    size_t b = strlen(suffix);
    return a >= b && memcmp(s + a - b, suffix, b) == 0;
}

/** Makes a bundle folder named base, or base with a number when that one is taken. */
static bool make_bundle_dir(const char *crash_dir, const char *base, char *out, size_t cap)
{
    for (int i = 0; i < BUNDLE_TRIES; ++i) {
        char name[BUNDLE_DIR_BYTES];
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

/** Reads the end of the game log and keeps a copy of it in the bundle. */
static void save_log_tail(const ShimmyCrashConfig *cfg, const char *dir, char *log_tail, size_t cap)
{
    log_tail[0] = '\0';
    if (!cfg->log_path || !cfg->log_path[0] || shimmy_fs_read_tail(cfg->log_path, log_tail, cap) <= 0) {
        return;
    }
    char log_out[SHIMMY_CRASH_PATH_MAX];
    if (shimmy_fs_join(log_out, sizeof log_out, dir, SHIMMY_CRASH_LOG_FILE)) {
        shimmy_fs_write(log_out, log_tail, strlen(log_tail), NULL, 0);
    }
}

/** The dialog body carries only the last lines of the log. The whole tail stays in its file. */
static const char *report_tail(const char *log_tail)
{
    size_t tail_len = strlen(log_tail);
    if (tail_len <= REPORT_LOG_BYTES) {
        return log_tail;
    }
    const char *tail = log_tail + tail_len - REPORT_LOG_BYTES;
    const char *nl = strchr(tail, '\n');
    if (nl && nl[1]) {
        return nl + 1;
    }
    return tail;
}

/** Moves the pending record into its bundle. */
static void keep_raw_record(const char *pending_path, const char *dir, const char *raw)
{
    char raw_out[SHIMMY_CRASH_PATH_MAX];
    if (!shimmy_fs_join(raw_out, sizeof raw_out, dir, SHIMMY_CRASH_RAW_FILE) ||
        !shimmy_fs_rename(pending_path, raw_out)) {
        /* The record must never show twice, so a record that cannot move is removed. */
        shimmy_fs_write(raw_out, raw, strlen(raw), NULL, 0);
        shimmy_fs_remove_file(pending_path);
    }
}

/** A torn or foreign record is kept beside the bundles for inspection, never shown. Its new name
 * starts with the time it was set aside, which orders the history. */
static void set_aside(const char *crash_dir, const char *pending_path)
{
    const char *slash = strrchr(pending_path, SHIMMY_SEP);
    if (!slash) {
        return;
    }
    char stamp[NUMBER_BYTES];
    utc_text((int64_t)time(NULL), stamp, sizeof stamp, true);
    char name[BUNDLE_DIR_BYTES];
    char bad[SHIMMY_CRASH_PATH_MAX];
    if (shimmy_format(name, sizeof name, "%s-%s%s", stamp, slash + 1, k_unreadable_suffix) &&
        shimmy_fs_join(bad, sizeof bad, crash_dir, name)) {
        shimmy_fs_rename(pending_path, bad);
    }
}

/** Writes the readable report of a bundle. */
static bool write_report(CollectState *st, ShimmyCrashBundle *b, const char *log_tail)
{
    static char report[SHIMMY_CRASH_REPORT_MAX + SHIMMY_CRASH_LOG_TAIL_MAX];
    size_t rlen =
        shimmy_crash_format_report(&b->record, st->cfg->desc, report_tail(log_tail), report, sizeof report);
    if (rlen == 0) {
        set_err(st->err, st->err_cap, "crash: the report does not fit");
        return false;
    }
    return shimmy_fs_join(b->report_path, sizeof b->report_path, b->dir, SHIMMY_CRASH_REPORT_FILE) &&
           shimmy_fs_write(b->report_path, report, rlen, st->err, st->err_cap);
}

/** Turns one pending record into a bundle. */
static bool bundle_one(CollectState *st, const char *pending_path)
{
    static char raw[RAW_RECORD_BYTES];
    static char log_tail[SHIMMY_CRASH_LOG_TAIL_MAX];
    if (shimmy_fs_read_text(pending_path, raw, sizeof raw) < 0) {
        return false;
    }
    ShimmyCrashBundle b;
    memset(&b, 0, sizeof b);
    if (!shimmy_crash_parse_record(raw, &b.record)) {
        set_aside(st->cfg->crash_dir, pending_path);
        return false;
    }
    char name[BUNDLE_NAME_BYTES];
    if (!shimmy_crash_bundle_name(&b.record, name, sizeof name) ||
        !make_bundle_dir(st->cfg->crash_dir, name, b.dir, sizeof b.dir)) {
        set_err(st->err, st->err_cap, "crash: cannot create the bundle folder");
        return false;
    }
    save_log_tail(st->cfg, b.dir, log_tail, sizeof log_tail);
    if (!write_report(st, &b, log_tail)) {
        return false;
    }
    keep_raw_record(pending_path, b.dir, raw);
    st->count++;
    if (!st->have_newest || b.record.time_unix >= st->newest->record.time_unix) {
        *st->newest = b;
        st->have_newest = true;
    }
    return true;
}

/* ---- history cap ---- */

/** Tells whether s starts with prefix. */
static bool starts_with(const char *s, const char *prefix)
{
    return strncmp(s, prefix, strlen(prefix)) == 0;
}

/** Answers s past its digits: exactly want of them, or with want 0 one or more. Else NULL. */
static const char *past_digits(const char *s, size_t want)
{
    if (!s) {
        return NULL;
    }
    size_t n = 0;
    while (s[n] >= '0' && s[n] <= '9') {
        ++n;
    }
    bool fits = want ? n == want : n > 0;
    return fits ? s + n : NULL;
}

/** The same behind a "-". NULL stays NULL. */
static const char *past_dash_digits(const char *s, size_t want)
{
    return s && *s == '-' ? past_digits(s + 1, want) : NULL;
}

/** Answers name past a leading "<YYYYMMDD-HHMMSS>-", or NULL. */
static const char *past_stamp(const char *name)
{
    const char *p = past_dash_digits(past_digits(name, STAMP_DATE_DIGITS), STAMP_TIME_DIGITS);
    return p && *p == '-' ? p + 1 : NULL;
}

/** Tells whether name is <stamp>-<pid> or <stamp>-<pid>-<n>. */
static bool is_bundle_name(const char *name)
{
    const char *p = past_digits(past_stamp(name), 0);
    if (p && *p == '-') {
        p = past_dash_digits(p, 0);
    }
    return p && *p == '\0';
}

/** Tells whether name is a set aside record, with or without a stamp. */
static bool is_unreadable_name(const char *name)
{
    const char *p = past_stamp(name);
    return starts_with(p ? p : name, SHIMMY_CRASH_PENDING_PREFIX) && ends_with(name, k_unreadable_suffix);
}

/** One pass over one kind of history. */
typedef struct {
    bool bundles;     /* Bundle folders, else set aside files. */
    const char *keep; /* A name that is counted and never removed, or NULL. */
    size_t count;
    char oldest[BUNDLE_DIR_BYTES];
} History;

/** Orders two names by age. A set aside file without a stamp is older than every stamped one. */
static bool is_older(const char *a, const char *b)
{
    bool a_bare = starts_with(a, SHIMMY_CRASH_PENDING_PREFIX);
    bool b_bare = starts_with(b, SHIMMY_CRASH_PENDING_PREFIX);
    return a_bare == b_bare ? strcmp(a, b) < 0 : a_bare;
}

/** Tells whether an entry belongs to the history a pass looks at. */
static bool in_history(const History *h, const char *name, bool is_dir)
{
    if (is_dir != h->bundles || strlen(name) >= sizeof h->oldest) {
        return false;
    }
    return h->bundles ? is_bundle_name(name) : is_unreadable_name(name);
}

/** Counts one name of the crash folder and remembers the oldest one that may go. */
static bool scan_history(const char *name, bool is_dir, void *userdata)
{
    History *h = (History *)userdata;
    if (!in_history(h, name, is_dir)) {
        return true;
    }
    h->count++;
    bool kept = h->keep && strcmp(name, h->keep) == 0;
    bool older = !h->oldest[0] || is_older(name, h->oldest);
    if (!kept && older) {
        shimmy_format_clip(h->oldest, sizeof h->oldest, "%s", name);
    }
    return true;
}

/** Removes the oldest entry a pass found. */
static bool remove_oldest(const char *crash_dir, const History *h)
{
    char path[SHIMMY_CRASH_PATH_MAX];
    if (!shimmy_fs_join(path, sizeof path, crash_dir, h->oldest)) {
        return false;
    }
    return h->bundles ? shimmy_fs_remove_tree(path, NULL, 0) : shimmy_fs_remove_file(path);
}

/** Removes the oldest entries of one kind until cap are left. False when one stays on disk. */
static bool prune_history(const char *crash_dir, History pass, size_t cap)
{
    for (;;) {
        History h = pass;
        if (!shimmy_fs_list(crash_dir, scan_history, &h)) {
            return false;
        }
        if (h.count <= cap || !h.oldest[0]) {
            return true;
        }
        if (!remove_oldest(crash_dir, &h)) {
            return false;
        }
    }
}

/** Holds bundles and set aside records to the cap of the config. */
static void cap_history(const CollectState *st)
{
    size_t cap = st->cfg->max_retained_bundles ? st->cfg->max_retained_bundles : SHIMMY_CRASH_MAX_RETAINED_DEFAULT;
    const char *slash = st->have_newest ? strrchr(st->newest->dir, SHIMMY_SEP) : NULL;
    History bundles = {true, slash ? slash + 1 : NULL, 0, ""};
    History unreadable = {false, NULL, 0, ""};
    bool bundles_ok = prune_history(st->cfg->crash_dir, bundles, cap);
    bool unreadable_ok = prune_history(st->cfg->crash_dir, unreadable, cap);
    if (!bundles_ok || !unreadable_ok) {
        set_err(st->err, st->err_cap, "crash: cannot remove old crash reports");
    }
}

/** Bundles one name of the crash folder when it is a pending record. */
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
    bool has_dir = cfg && cfg->crash_dir && cfg->crash_dir[0];
    if (!has_dir || !newest) {
        set_err(err, err_cap, "crash: missing crash folder");
        return 0;
    }
    memset(newest, 0, sizeof *newest);
    CollectState st = {cfg, newest, false, 0, err, err_cap};
    if (!shimmy_fs_is_dir(cfg->crash_dir)) {
        return 0;
    }
    shimmy_fs_list(cfg->crash_dir, collect_entry, &st);
    cap_history(&st);
    return st.count;
}

int shimmy_crash_check_pending(const ShimmyCrashConfig *cfg)
{
    ShimmyCrashBundle newest;
    char err[CAUSE_BYTES];
    err[0] = '\0';
    int n = shimmy_crash_collect_pending(cfg, &newest, err, sizeof err);
    if (err[0]) {
        (void)fprintf(stderr, "%s\n", err);
    }
    if (n <= 0) {
        return n;
    }
    (void)fprintf(stderr, "%s crashed. The report is in %s\n",
                  pick(newest.record.title, cfg->desc ? cfg->desc->title : NULL, "The game"), newest.dir);
    if (!cfg->headless) {
        shimmy_crash_show_report(cfg->desc, &newest);
    }
    return n;
}
