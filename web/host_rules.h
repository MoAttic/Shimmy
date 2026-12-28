/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_WEB_HOST_RULES_H
#define SHIMMY_WEB_HOST_RULES_H

/* The rules of the page host that need no page: what isolates a page, which names an inbox takes, the
 * last lines of a game and the bytes of a zip file. */

#include <stddef.h>
#include <stdint.h>
#include <time.h>

/** What the browser says about the page. A header that the server does not send is NULL. */
typedef struct {
    bool secure;
    bool isolated;
    bool framed;
    const char *opener_policy;
    const char *embedder_policy;
} HostPage;

/** Names each cause that keeps a page from cross-origin isolation, one on a line. Threads and shared
 * memory exist only on an isolated page. Answers false, with an empty text, when it is isolated. */
bool host_isolation_problems(const HostPage *page, char *out, size_t cap);

/** Writes the name a file gets in the inbox. accept is a list such as ".sav,.zip". Answers false with
 * the refusal in out for a type the list does not hold or a name that does not fit. */
bool host_inbox_name(const char *name, const char *accept, char *out, size_t cap);

/** How many lines the log keeps. */
enum { HOST_LOG_LINES = 60 };

/** The last lines of the game. Clear it to zero before the first use. */
typedef struct {
    char *lines[HOST_LOG_LINES];
    size_t next;
} HostLog;

/** Keeps a copy of one line in place of the oldest. */
void host_log_add(HostLog *log, const char *line);

/** Answers the kept lines, oldest first, on the heap. NULL without memory. */
char *host_log_text(const HostLog *log);

/** Frees every line. */
void host_log_clear(HostLog *log);

/** The sizes of the three zip records. */
enum { HOST_ZIP_LOCAL_BYTES = 30, HOST_ZIP_CENTRAL_BYTES = 46, HOST_ZIP_END_BYTES = 22 };

/** One stored file of a zip. */
typedef struct {
    size_t name_bytes;
    uint32_t crc;
    uint32_t size;
    uint32_t offset; /* Where its local record starts. */
    struct tm changed;
} HostZipEntry;

/** The whole zip: its files and where the directory lies. */
typedef struct {
    size_t files;
    uint32_t directory_offset;
    uint32_t directory_bytes;
} HostZipEnd;

/** Writes the record in front of a stored file. The name follows it, then the bytes. */
void host_zip_local(const HostZipEntry *entry, uint8_t out[static HOST_ZIP_LOCAL_BYTES]);

/** Writes the directory record of a file. The name follows it. */
void host_zip_central(const HostZipEntry *entry, uint8_t out[static HOST_ZIP_CENTRAL_BYTES]);

/** Writes the record that ends the zip. */
void host_zip_end(const HostZipEnd *end, uint8_t out[static HOST_ZIP_END_BYTES]);

/** Tells whether a zip without the 64 bit extension can hold this many files and bytes. */
bool host_zip_fits(size_t files, double bytes);

#endif
