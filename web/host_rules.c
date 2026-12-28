/* SPDX-License-Identifier: MIT */
/* The rules of the page host that need no page. The Linux build tests them. */
#include "host_rules.h"

#include "shimmy_format.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

/** A header value or a file type, without the text around it. */
typedef struct {
    const char *at;
    size_t length;
} Word;

/** Cuts the text before a mark and trims its blanks. */
static Word word_before(const char *text, char mark)
{
    while (*text == ' ') {
        ++text;
    }
    const char *end = strchr(text, mark);
    size_t length = end ? (size_t)(end - text) : strlen(text);
    while (length > 0 && text[length - 1] == ' ') {
        --length;
    }
    return (Word){text, length};
}

/** Tells whether a policy header has a value. What follows a semicolon is a parameter. */
static bool policy_is(const char *header, const char *value)
{
    if (!header) {
        return false;
    }
    Word word = word_before(header, ';');
    return word.length == strlen(value) && strncmp(word.at, value, word.length) == 0;
}

/** Text that grows inside a buffer. It is cut at the end of the buffer. */
typedef struct {
    char *out;
    size_t cap;
    size_t used;
} Lines;

/** Appends a line of up to three parts. */
static void add_line(Lines *lines, const char *first, const char *second, const char *third)
{
    if (lines->used + 1 >= lines->cap) {
        return;
    }
    const char *gap = lines->used > 0 ? "\n" : "";
    shimmy_format_clip(lines->out + lines->used, lines->cap - lines->used, "%s%s%s%s", gap, first, second, third);
    lines->used += strlen(lines->out + lines->used);
}

bool host_isolation_problems(const HostPage *page, char *out, size_t cap)
{
    out[0] = '\0';
    if (page->isolated) {
        return false;
    }
    Lines lines = {out, cap, 0};
    if (!page->secure) {
        add_line(&lines, "The page must come from an https address or from localhost.", "", "");
        return true;
    }
    if (!policy_is(page->opener_policy, "same-origin")) {
        add_line(&lines, "Cross-Origin-Opener-Policy is ", page->opener_policy ? page->opener_policy : "missing",
                 ". The server must send same-origin.");
    }
    bool embedder = policy_is(page->embedder_policy, "require-corp") || policy_is(page->embedder_policy, "credentialless");
    if (!embedder) {
        add_line(&lines, "Cross-Origin-Embedder-Policy is ", page->embedder_policy ? page->embedder_policy : "missing",
                 ". The server must send require-corp.");
    }
    if (page->framed) {
        add_line(&lines, "The outer page must send both headers too, and its frame needs ",
                 "allow=\"cross-origin-isolated\".", "");
    }
    if (lines.used == 0) {
        add_line(&lines, "The browser did not isolate this page, although the server sent both headers.", "", "");
    }
    return true;
}

/** Tells whether a name ends in a file type, in any case. */
static bool has_type(const char *name, Word type)
{
    size_t length = strlen(name);
    if (type.length == 0 || type.length > length) {
        return false;
    }
    const char *tail = name + (length - type.length);
    for (size_t i = 0; i < type.length; ++i) {
        if (tolower((unsigned char)tail[i]) != tolower((unsigned char)type.at[i])) {
            return false;
        }
    }
    return true;
}

/** Tells whether a name has one of the types of a list. */
static bool is_accepted(const char *name, const char *accept)
{
    for (const char *at = accept; at; at = strchr(at, ',')) {
        at += *at == ',';
        if (has_type(name, word_before(at, ','))) {
            return true;
        }
    }
    return false;
}

/** Writes why a file is refused, such as "a.txt is not a .sav or .zip file." */
static void refuse_type(const char *name, const char *accept, char *out, size_t cap)
{
    shimmy_format_clip(out, cap, "%s is not a ", name);
    const char *gap = "";
    for (const char *at = accept; at; at = strchr(at, ',')) {
        at += *at == ',';
        Word type = word_before(at, ',');
        size_t used = strlen(out);
        shimmy_format_clip(out + used, cap - used, "%s%.*s", gap, (int)type.length, type.at);
        gap = " or ";
    }
    size_t used = strlen(out);
    shimmy_format_clip(out + used, cap - used, " file.");
}

bool host_inbox_name(const char *name, const char *accept, char *out, size_t cap)
{
    if (!is_accepted(name, accept)) {
        refuse_type(name, accept, out, cap);
        return false;
    }
    if (!shimmy_format(out, cap, "%s", name)) {
        shimmy_format_clip(out, cap, "The name of the file is too long.");
        return false;
    }
    for (char *at = out; (at = strpbrk(at, "\\/:")) != NULL;) {
        *at = '_';
    }
    return true;
}

void host_log_add(HostLog *log, const char *line)
{
    size_t bytes = strlen(line) + 1;
    char *copy = (char *)malloc(bytes);
    if (!copy) {
        return;
    }
    memcpy(copy, line, bytes);
    free(log->lines[log->next]);
    log->lines[log->next] = copy;
    log->next = (log->next + 1) % HOST_LOG_LINES;
}

char *host_log_text(const HostLog *log)
{
    size_t bytes = 1;
    for (size_t i = 0; i < HOST_LOG_LINES; ++i) {
        bytes += log->lines[i] ? strlen(log->lines[i]) + 1 : 0;
    }
    char *text = (char *)malloc(bytes);
    if (!text) {
        return NULL;
    }
    size_t used = 0;
    for (size_t i = 0; i < HOST_LOG_LINES; ++i) {
        const char *line = log->lines[(log->next + i) % HOST_LOG_LINES];
        if (!line) {
            continue;
        }
        if (used > 0) {
            text[used++] = '\n';
        }
        size_t length = strlen(line);
        memcpy(text + used, line, length);
        used += length;
    }
    text[used] = '\0';
    return text;
}

void host_log_clear(HostLog *log)
{
    for (size_t i = 0; i < HOST_LOG_LINES; ++i) {
        free(log->lines[i]);
        log->lines[i] = NULL;
    }
    log->next = 0;
}

/** The numbers of the zip format, from its APPNOTE. */
static const uint32_t LOCAL_MAGIC = 0x04034b50u;
static const uint32_t CENTRAL_MAGIC = 0x02014b50u;
static const uint32_t END_MAGIC = 0x06054b50u;
static const uint32_t VERSION_2_0 = 20;
static const uint32_t UTF8_NAMES = 0x0800;

/** The record holds sizes in 32 bits and counts in 16 bits. Room stays for the records themselves. */
static const double BYTES_MAX = 0xf0000000;
static const size_t FILES_MAX = 0xfffe;

/** How a DOS date packs its parts. */
static const unsigned HOUR_SHIFT = 11;
static const unsigned MINUTE_SHIFT = 5;
static const unsigned YEAR_SHIFT = 9;
static const unsigned MONTH_SHIFT = 5;

/** DOS years count from 1980 and struct tm counts from 1900. */
enum { DOS_YEAR = 80, BYTE_BITS = 8 };

/** Writes the low bytes of a value, lowest first. Answers the place after them. */
static uint8_t *put(uint8_t *at, size_t bytes, uint32_t value)
{
    for (size_t i = 0; i < bytes; ++i) {
        *at++ = (uint8_t)(value >> (BYTE_BITS * i));
    }
    return at;
}

/** Writes a 16 bit field. */
static uint8_t *put16(uint8_t *at, uint32_t value)
{
    return put(at, sizeof(uint16_t), value);
}

/** Writes a 32 bit field. */
static uint8_t *put32(uint8_t *at, uint32_t value)
{
    return put(at, sizeof(uint32_t), value);
}

/** Writes the fields both file records share: version 2.0, UTF-8 names and no compression. */
static uint8_t *put_shared(uint8_t *at, const HostZipEntry *entry)
{
    const struct tm *when = &entry->changed;
    /* DOS keeps every second second. A date before 1980 has no form, so it becomes the first one. */
    unsigned time = (unsigned)when->tm_hour << HOUR_SHIFT | (unsigned)when->tm_min << MINUTE_SHIFT |
                    (unsigned)when->tm_sec / 2;
    unsigned year = when->tm_year > DOS_YEAR ? (unsigned)(when->tm_year - DOS_YEAR) : 0;
    unsigned date = year << YEAR_SHIFT | (unsigned)(when->tm_mon + 1) << MONTH_SHIFT | (unsigned)when->tm_mday;
    at = put16(at, VERSION_2_0);
    at = put16(at, UTF8_NAMES);
    at = put16(at, 0);
    at = put16(at, time);
    at = put16(at, date);
    at = put32(at, entry->crc);
    at = put32(at, entry->size);
    at = put32(at, entry->size);
    return put16(at, (uint32_t)entry->name_bytes);
}

void host_zip_local(const HostZipEntry *entry, uint8_t out[static HOST_ZIP_LOCAL_BYTES])
{
    uint8_t *at = put_shared(put32(out, LOCAL_MAGIC), entry);
    put16(at, 0); /* no extra field */
}

void host_zip_central(const HostZipEntry *entry, uint8_t out[static HOST_ZIP_CENTRAL_BYTES])
{
    memset(out, 0, HOST_ZIP_CENTRAL_BYTES);
    put_shared(put16(put32(out, CENTRAL_MAGIC), VERSION_2_0), entry);
    put32(out + HOST_ZIP_CENTRAL_BYTES - sizeof(uint32_t), entry->offset);
}

void host_zip_end(const HostZipEnd *end, uint8_t out[static HOST_ZIP_END_BYTES])
{
    uint8_t *at = put32(out, END_MAGIC);
    at = put32(at, 0); /* one disk */
    at = put16(at, (uint32_t)end->files);
    at = put16(at, (uint32_t)end->files);
    at = put32(at, end->directory_bytes);
    at = put32(at, end->directory_offset);
    put16(at, 0); /* no comment */
}

bool host_zip_fits(size_t files, double bytes)
{
    return files <= FILES_MAX && bytes <= BYTES_MAX;
}
