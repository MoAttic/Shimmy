/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_STANDARD_INTERNAL_H
#define SHIMMY_STANDARD_INTERNAL_H

#include "shimmy_standard.h"

/** Sizes of the buffers the check works with. */
enum { STANDARD_PATH_BYTES = 4096, STANDARD_MESSAGE_BYTES = 192 };

/** A growing list of heap strings. */
typedef struct {
    char **items;
    size_t count;
    size_t cap;
} StandardList;

/** A growing NUL terminated text. */
typedef struct {
    char *data;
    size_t len;
    size_t cap;
} StandardText;

/** One run of the check over a tree. */
typedef struct {
    const char *root;
    ShimmyStandardFn report;
    void *userdata;
    size_t findings;
    bool failed; /* A read or an allocation failed, so the answer is not complete. */
    StandardList files; /* Paths below root with forward slashes, sorted. */
    StandardText packaging; /* The text of every packaging script. */
} StandardRun;

/** Reports one broken rule and counts it. */
void shimmy_standard_report(StandardRun *run, const char *path, const char *rule, const char *message);

/** Reports one broken rule at a line of a file, counted from the offset of the match. */
void shimmy_standard_report_at(StandardRun *run, const char *rel, const char *rule, const char *message,
                               size_t line);

/** Returns the line number of an offset, the first line being 1. */
size_t shimmy_standard_line(const char *text, size_t offset);

/** Reads a file below root into text. A failure marks the run as failed. */
bool shimmy_standard_read(StandardRun *run, const char *rel, StandardText *text);

/** Appends bytes to a text and keeps it terminated. A failure marks the run as failed. */
bool shimmy_standard_append(StandardRun *run, StandardText *text, const char *data, size_t len);

/** Adds a copy of a string to a list. A failure marks the run as failed. */
bool shimmy_standard_push(StandardRun *run, StandardList *list, const char *item);

/** Sorts a list by the bytes of its strings. */
void shimmy_standard_sort(StandardList *list);

/** Frees a list and its strings. */
void shimmy_standard_list_free(StandardList *list);

/** Tells whether a path names a C or C++ unit or header. */
bool shimmy_standard_is_source(const char *rel);

/** Tells whether a character belongs to an identifier. */
bool shimmy_standard_is_word(char c);

/** Finds needle in text without regard to the case of ASCII letters. */
const char *shimmy_standard_find_ci(const char *text, const char *needle);

/** Tells whether the len bytes at p stand alone between characters that are no identifier. */
bool shimmy_standard_alone(const char *text, const char *p, size_t len);

/** The kind of value a manifest key must hold. */
typedef enum { STANDARD_VALUE_NUMBER, STANDARD_VALUE_ANY, STANDARD_VALUE_WORD } StandardValue;

/** Tells whether text assigns a value of that kind to key. With first_on_line the key opens its line. */
bool shimmy_standard_has_key(const char *text, const char *key, StandardValue value, bool first_on_line);

/** Tells whether lower case workflow text runs a YARA-X scan. */
bool shimmy_standard_has_scan(const char *lowered);

/** Tells whether one line removes the user folder. */
bool shimmy_standard_destroys_user(const char *line, size_t len);

/** Returns the length of a banned host hotkey that starts at p, or 0. */
size_t shimmy_standard_hotkey(const char *text, const char *p);

/** Returns the length of the legacy path word that starts at p, or 0. */
size_t shimmy_standard_legacy_word(const char *text, const char *p);

/** Returns the length of the string literal that opens at p, quotes included, or 0. */
size_t shimmy_standard_literal(const char *p);

/** Tells whether the body of a literal reads as a path or an identifier and as no sentence. */
bool shimmy_standard_path_like(const char *body, size_t len);

/** Checks the rules of packs, the install manifest and the user folder. */
void shimmy_standard_packs(StandardRun *run);

/** Checks the host hotkeys and the strings a player reads. */
void shimmy_standard_ui(StandardRun *run);

#endif
