/* SPDX-License-Identifier: MIT */
/* The download of the saves: every stored file but the inbox, in one zip without compression. The
 * bytes stay in the files of the browser, so a large save never sits whole in memory. */
#include "host.h"

#include "shimmy/payload.h"
#include "shimmy_format.h"

#include <stdlib.h>
#include <string.h>
#include <time.h>

/** How long the browser gets to start the download, and how long a failure shows, in milliseconds. */
enum { DOWNLOAD_MS = 60000, FAILURE_MS = 4000 };

/** Bytes of a file that the checksum reads at once. */
enum { READ_BYTES = 65536 };

/** The time of a file counts in milliseconds. */
static const double MS_PER_SECOND = 1000.0;

/** A folder that is being listed. */
typedef struct Folder {
    struct Folder *parent;
    JsRef entries; /* kept */
    char path[HOST_PATH_BYTES];
} Folder;

/** One download from the first folder to the finished zip. */
typedef struct {
    Host *h;
    JsRef answer; /* A kept js_deferred, or JS_UNDEFINED. */
    Folder *folder;
    JsRef names; /* kept: the paths found */
    JsRef files; /* kept: the file of each path */
    JsRef parts; /* kept: the pieces of the zip */
    JsRef directory; /* kept: the pieces of its directory */
    JsRef reader; /* kept */
    int next;
    char *name;
    HostZipEntry entry;
    HostZipEnd end;
} Export;

static void next_entry(Export *e);
static void next_save(Export *e);

/** Adds values to the end of an array. */
static void push(JsRef array, JsArgs values)
{
    js_call(array, "push", values);
}

/** Closes the folder that was listed last. */
static void leave_folder(Export *e)
{
    Folder *done = e->folder;
    e->folder = done->parent;
    js_drop(&done->entries);
    free(done);
}

/** Clears the failure from the page. */
static void on_failure_read(void *ctx, JsRef value, JsRef error)
{
    (void)value;
    (void)error;
    host_set_status((Host *)ctx, "");
}

/** Shows why there is no download, on the crash card when it is open. */
static void show_failure(Host *h, JsRef error)
{
    char text[HOST_TEXT_BYTES];
    host_message(error, text, sizeof text);
    host_note(h, text);
    if (h->crashed) {
        host_write(h->crash_message, text);
        return;
    }
    host_set_status(h, text);
    js_call(js_global(), "setTimeout", JS_ARGS(js_function((JsThen){on_failure_read, h}), js_number(FAILURE_MS)));
}

/** Ends a download and frees it. */
static void end_export(Export *e, JsRef error)
{
    if (e->answer) {
        js_call(e->answer, error ? "reject" : "resolve", JS_ARGS(error));
        js_drop(&e->answer);
    } else if (error) {
        show_failure(e->h, error);
    }
    while (e->folder) {
        leave_folder(e);
    }
    js_drop(&e->names);
    js_drop(&e->files);
    js_drop(&e->parts);
    js_drop(&e->directory);
    js_drop(&e->reader);
    free(e->name);
    free(e);
}

/** Forgets the address of the finished download. */
static void on_downloaded(void *ctx, JsRef value, JsRef error)
{
    JsRef *address = (JsRef *)ctx;
    (void)value;
    (void)error;
    js_call(js_get(js_global(), "URL"), "revokeObjectURL", JS_ARGS(*address));
    js_drop(address);
    free(address);
}

/** Gives the zip to the browser as a download. */
static void download(const Export *e, JsRef zip)
{
    JsRef address = js_call(js_get(js_global(), "URL"), "createObjectURL", JS_ARGS(zip));
    char name[HOST_TEXT_BYTES];
    shimmy_format_clip(name, sizeof name, "%s-saves.zip", e->h->title);
    JsRef link = host_element("a", "");
    js_set(link, "href", address);
    js_set_text(link, "download", name);
    js_call(link, "click", JS_NO_ARGS);

    JsRef *kept = (JsRef *)malloc(sizeof *kept);
    if (kept) {
        *kept = js_keep(address);
        js_call(js_global(), "setTimeout", JS_ARGS(js_function((JsThen){on_downloaded, kept}), js_number(DOWNLOAD_MS)));
    }
}

/** Puts the directory behind the files and downloads the zip. */
static void finish_zip(Export *e)
{
    uint8_t end[HOST_ZIP_END_BYTES];
    host_zip_end(&e->end, end);
    JsRef pieces = js_call(e->parts, "concat", JS_ARGS(e->directory, js_bytes(end, sizeof end)));
    JsRef options = js_object();
    js_set_text(options, "type", "application/zip");
    JsRef zip = js_new("Blob", JS_ARGS(pieces, options));
    JsRef failed = js_thrown();
    if (!failed) {
        download(e, zip);
    }
    end_export(e, failed);
}

/** Adds a file whose checksum is known to the zip. */
static void add_save(Export *e)
{
    JsRef name = js_bytes(e->name, e->entry.name_bytes);
    uint8_t local[HOST_ZIP_LOCAL_BYTES];
    uint8_t central[HOST_ZIP_CENTRAL_BYTES];
    host_zip_local(&e->entry, local);
    host_zip_central(&e->entry, central);
    push(e->parts, JS_ARGS(js_bytes(local, sizeof local), name, js_item(e->files, e->next)));
    push(e->directory, JS_ARGS(js_bytes(central, sizeof central), name));
    e->end.directory_offset += (uint32_t)(sizeof local + e->entry.name_bytes) + e->entry.size;
    e->end.directory_bytes += (uint32_t)(sizeof central + e->entry.name_bytes);
    free(e->name);
    e->name = NULL;
    js_drop(&e->reader);
    e->next += 1;
    next_save(e);
}

/** Counts a piece of a file into its checksum. */
static void on_piece(void *ctx, JsRef piece, JsRef error)
{
    static uint8_t bytes[READ_BYTES];
    Export *e = (Export *)ctx;
    if (error) {
        end_export(e, error);
        return;
    }
    if (js_get_bool(piece, "done")) {
        add_save(e);
        return;
    }
    JsRef value = js_get(piece, "value");
    size_t offset = 0;
    size_t got = js_read(value, offset, bytes, sizeof bytes);
    while (got > 0) {
        e->entry.crc = shimmy_crc32(e->entry.crc, bytes, got);
        offset += got;
        got = js_read(value, offset, bytes, sizeof bytes);
    }
    js_async(e->reader, "read", JS_NO_ARGS, (JsThen){on_piece, e});
}

/** Reads the next file for its checksum, or ends the zip. */
static void next_save(Export *e)
{
    if ((size_t)e->next == e->end.files) {
        finish_zip(e);
        return;
    }
    JsRef file = js_item(e->files, e->next);
    e->name = js_to_text(js_item(e->names, e->next));
    e->entry = (HostZipEntry){.name_bytes = e->name ? strlen(e->name) : 0,
                              .size = (uint32_t)js_get_number(file, "size"),
                              .offset = e->end.directory_offset};
    time_t changed = (time_t)(js_get_number(file, "lastModified") / MS_PER_SECOND);
    localtime_r(&changed, &e->entry.changed);
    JsRef stream = js_call(file, "stream", JS_NO_ARGS);
    e->reader = js_keep(js_call(stream, "getReader", JS_NO_ARGS));
    js_async(e->reader, "read", JS_NO_ARGS, (JsThen){on_piece, e});
}

/** Starts the zip once every file is known. */
static void begin_zip(Export *e)
{
    e->end.files = (size_t)js_length(e->files);
    if (e->end.files == 0) {
        end_export(e, js_error("There are no saves yet."));
        return;
    }
    double bytes = 0;
    for (size_t i = 0; i < e->end.files; ++i) {
        bytes += js_get_number(js_item(e->files, (int)i), "size");
    }
    if (!host_zip_fits(e->end.files, bytes)) {
        end_export(e, js_error("The saves are too large for one zip file."));
        return;
    }
    next_save(e);
}

/** Starts the list of a folder. */
static void enter_folder(Export *e, JsRef handle, const char *path)
{
    Folder *folder = (Folder *)calloc(1, sizeof *folder);
    if (!folder || !shimmy_format(folder->path, sizeof folder->path, "%s", path)) {
        free(folder);
        end_export(e, js_error("The saves have too many folders."));
        return;
    }
    folder->parent = e->folder;
    folder->entries = js_keep(js_call(handle, "entries", JS_NO_ARGS));
    e->folder = folder;
    next_entry(e);
}

/** Takes a file that was found. */
static void on_file(void *ctx, JsRef file, JsRef error)
{
    Export *e = (Export *)ctx;
    if (error) {
        end_export(e, error);
        return;
    }
    push(e->files, JS_ARGS(file));
    next_entry(e);
}

/** Takes one entry of a folder. The inbox stays out, but only at the top. */
static void take_entry(Export *e, const char *name, JsRef handle)
{
    bool top = e->folder->parent == NULL;
    if (top && strcmp(name, "inbox") == 0) {
        next_entry(e);
        return;
    }
    char *kind = js_get_text(handle, "kind");
    bool is_folder = kind && strcmp(kind, "directory") == 0;
    free(kind);
    char path[HOST_PATH_BYTES];
    if (!shimmy_format(path, sizeof path, "%s%s%s", e->folder->path, name, is_folder ? "/" : "")) {
        end_export(e, js_error("The path of a save is too long."));
        return;
    }
    if (is_folder) {
        enter_folder(e, handle, path);
        return;
    }
    push(e->names, JS_ARGS(js_text(path)));
    js_async(handle, "getFile", JS_NO_ARGS, (JsThen){on_file, e});
}

/** Handles the next entry of the folder, or its end. */
static void on_entry(void *ctx, JsRef item, JsRef error)
{
    Export *e = (Export *)ctx;
    if (error) {
        end_export(e, error);
        return;
    }
    if (!js_get_bool(item, "done")) {
        JsRef entry = js_get(item, "value");
        char *name = js_to_text(js_item(entry, 0));
        take_entry(e, name ? name : "", js_item(entry, 1));
        free(name);
        return;
    }
    leave_folder(e);
    if (e->folder) {
        next_entry(e);
    } else {
        begin_zip(e);
    }
}

/** Asks for the next entry of the folder. */
static void next_entry(Export *e)
{
    js_async(e->folder->entries, "next", JS_NO_ARGS, (JsThen){on_entry, e});
}

/** Lists the storage of the page. */
static void on_storage(void *ctx, JsRef folder, JsRef error)
{
    if (error) {
        end_export((Export *)ctx, error);
        return;
    }
    enter_folder((Export *)ctx, folder, "");
}

void host_export_saves(Host *h, JsRef answer)
{
    Export *e = (Export *)calloc(1, sizeof *e);
    if (!e) {
        abort(); /* The page is out of memory. */
    }
    e->h = h;
    e->answer = answer;
    e->names = js_keep(js_array(JS_NO_ARGS));
    e->files = js_keep(js_array(JS_NO_ARGS));
    e->parts = js_keep(js_array(JS_NO_ARGS));
    e->directory = js_keep(js_array(JS_NO_ARGS));
    if (!h->storage) {
        end_export(e, js_error("The game has no storage open."));
        return;
    }
    JsRef storage = js_get(js_get(js_global(), "navigator"), "storage");
    js_async(storage, "getDirectory", JS_NO_ARGS, (JsThen){on_storage, e});
}
