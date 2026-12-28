/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_WEB_HOST_H
#define SHIMMY_WEB_HOST_H

/* The page host of a game: one program in one page. host.c starts the game, host_cards.c shows the
 * cards, host_inbox.c takes files and host_saves.c gives them back. */

#include "host_rules.h"
#include "js.h"

#include <stddef.h>

/** Longest text of a card and longest path of a file, in bytes. */
enum { HOST_TEXT_BYTES = 4096, HOST_PATH_BYTES = 4096 };

/** Files that wait for the inbox. addFiles waits for the answer. A drop has none. */
typedef struct HostBatch {
    struct HostBatch *next;
    JsRef files; /* kept */
    int index;
    int count;
    JsRef answer; /* A kept js_deferred, or JS_UNDEFINED. */
} HostBatch;

/** The file that is being written. It gets its real name only when it is complete. */
typedef struct {
    JsRef file;   /* kept */
    JsRef stream; /* kept */
    double size;
    double done;
    char name[HOST_PATH_BYTES];
    char path[HOST_PATH_BYTES];
    char partial[HOST_PATH_BYTES];
} HostUpload;

/** The page host. Every JsRef in it is kept. */
typedef struct {
    JsRef options;
    JsRef container;
    JsRef started; /* The js_deferred behind the promise "started". */
    JsRef ending;  /* The AbortController that takes every listener down with the game. */
    JsRef observer;
    JsRef module; /* The module object of the game. */
    char *address;
    char *storage; /* Where the game mounted its storage. */
    char *title;
    char *accept; /* The file types of the inbox, or NULL without one. */
    double chunk_bytes;
    bool whole_page; /* Every key of the page belongs to the game. */
    bool running;
    bool crashed;
    int next_api;
    HostLog log;

    JsRef root;
    JsRef canvas;
    JsRef status;
    JsRef status_text;
    JsRef crash;
    JsRef crash_message;
    JsRef crash_log;
    JsRef crash_save;
    JsRef crash_reload;
    JsRef crash_copy;
    JsRef drop;
    JsRef drop_status;
    JsRef drop_progress;
    JsRef drop_picker;
    bool drop_opened; /* A drag opened the zone, so it closes with the drag. */

    JsRef inbox;
    JsRef inbox_names;
    int inbox_ready;
    HostBatch *batches;
    HostUpload upload;
} Host;

/** Writes the message of an error, or the value itself. */
void host_message(JsRef reason, char *out, size_t cap);

/** Keeps a line for the crash card. */
void host_remember(Host *h, const char *line);
/** Keeps a line and writes it to the console. */
void host_note(Host *h, const char *line);
/** Keeps the message of an error and writes it to the console. */
void host_note_error(Host *h, JsRef error);

/** Ends the game: the page takes no more events for it. */
void host_stop(Host *h);
/** Ends the game and shows why. Only the first reason counts. */
void host_fail(Host *h, const char *message);
/** Ends the start with an error, which "started" rejects with. */
void host_start_failed(Host *h, JsRef error);
/** Ends the start well. */
void host_start_done(Host *h);

/** Builds the canvas and the cards inside the container. */
void host_build(Host *h);
/** Sets the text of an element. */
void host_write(JsRef element, const char *text);
/** Shows or hides an element. */
void host_show(JsRef element, bool shown);
/** Shows a line over the game, or nothing for an empty one. */
void host_set_status(Host *h, const char *text);
/** Shows the crash card with the last lines of the game. */
void host_show_crash(Host *h, const char *message);
/** Makes an element with a class name, or none for an empty one. */
JsRef host_element(const char *tag, const char *class_name);
/** Makes a button. */
JsRef host_button(const char *text, JsThen pressed);
/** Makes a hidden card with a heading. Keys pressed on it stay on it. */
JsRef host_card(const char *class_name, const char *heading);
/** Puts elements into another one. */
void host_append(JsRef parent, JsArgs children);

/** Builds the drop zone. */
JsRef host_build_drop(Host *h);
/** Clears unfinished files and opens the drop zone. Ends the start. */
void host_open_inbox(Host *h);
/** Takes a list of files. answer is a kept js_deferred or JS_UNDEFINED. */
void host_add_files(Host *h, JsRef files, JsRef answer);

/** Downloads everything the game keeps, without the inbox. It reads the browser storage itself, so it
 * still works after a crash. answer is a kept js_deferred, or JS_UNDEFINED to show a failure. */
void host_export_saves(Host *h, JsRef answer);

#endif
