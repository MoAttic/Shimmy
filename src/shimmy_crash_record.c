/* SPDX-License-Identifier: MIT */
/* Async-signal-safe record composer. Every function in this file touches only its arguments and
 * the stack: no allocation, no stdio, no locale and no library call, so the POSIX signal handler
 * and the Windows exception filter may call it while the process is crashing. */

#include "shimmy_crash_internal.h"

typedef struct {
    char *buf;
    size_t cap;
    size_t used;
    bool overflow;
} Out;

static void put_bytes(Out *o, const char *s, size_t n)
{
    if (o->overflow)
        return;
    if (n > o->cap - o->used - 1) {
        o->overflow = true;
        return;
    }
    for (size_t i = 0; i < n; ++i)
        o->buf[o->used + i] = s[i];
    o->used += n;
}

static void put_str(Out *o, const char *s)
{
    size_t n = 0;
    if (s)
        while (s[n] && n < 256)
            ++n;
    /* A static name never holds a line break, but the record format must stay one key per line. */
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
    for (size_t i = 0; i < n; ++i)
        rev[i] = tmp[n - 1 - i];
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
    for (int i = 0; i < digits; ++i)
        tmp[2 + i] = hex[(v >> (4 * (digits - 1 - i))) & 15u];
    put_bytes(o, tmp, (size_t)(2 + digits));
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

size_t shimmy_crash_compose_record(char *buf, size_t cap, const char *header, size_t header_len, const ShimmyCrashCapture *c)
{
    if (!buf || cap < 2 || !c)
        return 0;
    Out o = {buf, cap, 0, false};
    if (header && header_len)
        put_bytes(&o, header, header_len);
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
    put_str(&o, "end=1");
    eol(&o);
    if (o.overflow)
        return 0;
    buf[o.used] = '\0';
    return o.used;
}
