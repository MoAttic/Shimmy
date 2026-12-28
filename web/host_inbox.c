/* SPDX-License-Identifier: MIT */
/* The inbox of the page host: the drop zone and the files that stream into the storage of the game. */
#include "host.h"

#include "shimmy_format.h"

#include <stdlib.h>
#include <string.h>

/** The folder of the storage that takes files. */
static const char INBOX[] = "inbox";

/** An unfinished file has this at the end of its name. */
static const char PARTIAL[] = ".part";

/** The property of an input, a progress bar and an iterator result. */
static const char VALUE[] = "value";

/** The class of the drop zone while a drag is over it. */
static const char OVER[] = "shimmy-over";

static void run_batch(Host *h);
static void next_file(Host *h);
static void read_chunk(Host *h);

/** Answers the file system of the game. */
static JsRef game_files(const Host *h)
{
    return js_get(h->module, "FS");
}

/** Ends the first batch and starts the one behind it. A drop shows its failure in the zone. */
static void end_batch(Host *h, JsRef error)
{
    HostBatch *batch = h->batches;
    h->batches = batch->next;
    if (h->drop) {
        host_show(h->drop_progress, false);
    }
    if (batch->answer) {
        js_call(batch->answer, error ? "reject" : "resolve", JS_ARGS(error));
        js_drop(&batch->answer);
    } else {
        char text[HOST_TEXT_BYTES] = "";
        if (error) {
            host_note_error(h, error);
            host_message(error, text, sizeof text);
        }
        host_write(h->drop_status, text);
        host_show(h->drop, error && !h->crashed);
    }
    js_drop(&batch->files);
    free(batch);
    if (h->batches) {
        run_batch(h);
    }
}

/** Lets the names of the current file go. */
static void drop_upload(Host *h)
{
    js_drop(&h->upload.file);
    js_drop(&h->upload.stream);
}

/** Gives the current file up and leaves nothing of it behind. */
static void abandon(Host *h, JsRef error)
{
    if (h->running) {
        js_call(game_files(h), "close", JS_ARGS(h->upload.stream));
        js_call(game_files(h), "unlink", JS_ARGS(js_text(h->upload.partial)));
    }
    drop_upload(h);
    end_batch(h, error);
}

/** Tells the game that a file is complete. Answers what failed. */
static JsRef hand_over(Host *h)
{
    const HostUpload *up = &h->upload;
    js_call(game_files(h), "close", JS_ARGS(up->stream));
    JsRef failed = js_thrown();
    if (failed) {
        return failed;
    }
    js_call(game_files(h), "rename", JS_ARGS(js_text(up->partial), js_text(up->path)));
    failed = js_thrown();
    if (failed) {
        return failed;
    }
    JsRef size = js_call(js_global(), "BigInt", JS_ARGS(js_number(up->size)));
    JsRef types = js_array(JS_ARGS(js_text("string"), js_text("number")));
    JsRef values = js_array(JS_ARGS(js_text(up->path), size));
    js_call(h->module, "ccall", JS_ARGS(js_text("shimmy_files_upload_done"), JS_UNDEFINED, types, values));
    return js_thrown();
}

/** Finishes the current file and goes on to the next one. */
static void finish_file(Host *h)
{
    JsRef failed = hand_over(h);
    drop_upload(h);
    if (failed) {
        end_batch(h, failed);
        return;
    }
    char line[HOST_TEXT_BYTES];
    shimmy_format_clip(line, sizeof line, "Added %s (%.0f bytes)", h->upload.path, h->upload.size);
    host_remember(h, line);
    h->batches->index += 1;
    next_file(h);
}

/** Writes one chunk of the current file. */
static void on_chunk(void *ctx, JsRef buffer, JsRef error)
{
    Host *h = (Host *)ctx;
    HostUpload *up = &h->upload;
    if (error) {
        abandon(h, error);
        return;
    }
    if (!h->running) {
        abandon(h, js_error("The game stopped."));
        return;
    }
    JsRef bytes = js_new("Uint8Array", JS_ARGS(buffer));
    JsRef length = js_get(bytes, "length");
    JsRef written =
        js_call(game_files(h), "write", JS_ARGS(up->stream, bytes, js_number(0), length, js_number(up->done)));
    JsRef failed = js_thrown();
    if (failed) {
        abandon(h, failed);
        return;
    }
    if (!js_same(written, length)) {
        char text[HOST_TEXT_BYTES];
        shimmy_format_clip(text, sizeof text, "%s does not fit. The browser is out of space.", up->name);
        abandon(h, js_error(text));
        return;
    }
    up->done += js_to_number(length);
    js_set(h->drop_progress, VALUE, js_number(up->done / up->size));
    read_chunk(h);
}

/** Reads the next chunk, so a large file never sits whole in memory. */
static void read_chunk(Host *h)
{
    HostUpload *up = &h->upload;
    if (up->done >= up->size) {
        finish_file(h);
        return;
    }
    JsRef chunk = js_call(up->file, "slice", JS_ARGS(js_number(up->done), js_number(up->done + h->chunk_bytes)));
    js_async(chunk, "arrayBuffer", JS_NO_ARGS, (JsThen){on_chunk, h});
}

/** Names the current file. Answers false with the refusal in the name. */
static bool name_upload(Host *h, const char *name)
{
    HostUpload *up = &h->upload;
    if (!host_inbox_name(name, h->accept, up->name, sizeof up->name)) {
        return false;
    }
    bool fits = shimmy_format(up->path, sizeof up->path, "%s/%s/%s", h->storage, INBOX, up->name) &&
                shimmy_format(up->partial, sizeof up->partial, "%s%s", up->path, PARTIAL);
    if (!fits) {
        shimmy_format_clip(up->name, sizeof up->name, "The name of the file is too long.");
    }
    return fits;
}

/** Opens a file of the batch for writing. */
static void begin_file(Host *h, JsRef file)
{
    HostUpload *up = &h->upload;
    char *name = js_get_text(file, "name");
    bool named = name_upload(h, name ? name : "");
    free(name);
    if (!named) {
        end_batch(h, js_error(up->name));
        return;
    }
    char text[HOST_TEXT_BYTES];
    shimmy_format_clip(text, sizeof text, "Adding %.4000s", up->name);
    host_write(h->drop_status, text);
    JsRef stream = js_call(game_files(h), "open", JS_ARGS(js_text(up->partial), js_text("w")));
    JsRef failed = js_thrown();
    if (failed) {
        end_batch(h, failed);
        return;
    }
    up->file = js_keep(file);
    up->stream = js_keep(stream);
    up->size = js_get_number(file, "size");
    up->done = 0;
    read_chunk(h);
}

/** Notes whether the browser keeps the storage, and ends the batch. */
static void on_persist(void *ctx, JsRef value, JsRef error)
{
    Host *h = (Host *)ctx;
    if (!error) {
        host_note(h, js_is_true(value) ? "Storage is persistent." : "Storage is best effort.");
    }
    end_batch(h, error);
}

/** Goes on with the next file of the batch, or ends it. */
static void next_file(Host *h)
{
    const HostBatch *batch = h->batches;
    if (batch->index < batch->count) {
        begin_file(h, js_item(batch->files, batch->index));
        return;
    }
    JsRef storage = js_get(js_get(js_global(), "navigator"), "storage");
    js_async(storage, "persist", JS_NO_ARGS, (JsThen){on_persist, h});
}

/** Starts the first batch. */
static void run_batch(Host *h)
{
    if (!h->drop) {
        end_batch(h, js_error("This game has no inbox."));
        return;
    }
    if (!h->running || !h->storage) {
        end_batch(h, js_error("The game has no storage open."));
        return;
    }
    host_show(h->drop_progress, true);
    next_file(h);
}

void host_add_files(Host *h, JsRef files, JsRef answer)
{
    HostBatch *batch = (HostBatch *)calloc(1, sizeof *batch);
    if (!batch) {
        abort(); /* The page is out of memory. */
    }
    JsRef list = js_call(js_get(js_global(), "Array"), "from", JS_ARGS(files));
    batch->files = js_keep(list);
    batch->count = js_length(list);
    batch->answer = answer;
    HostBatch **last = &h->batches;
    while (*last) {
        last = &(*last)->next;
    }
    *last = batch;
    if (h->batches == batch) {
        run_batch(h);
    }
}

/** Takes files from the zone. An empty list is a picker the player closed. */
static void receive(Host *h, JsRef files)
{
    if (js_length(files) > 0) {
        host_add_files(h, files, JS_UNDEFINED);
    }
}

/** Takes the files the player picked. */
static void on_picked(void *ctx, JsRef event, JsRef error)
{
    Host *h = (Host *)ctx;
    (void)event;
    (void)error;
    JsRef files = js_call(js_get(js_global(), "Array"), "from", JS_ARGS(js_get(h->drop_picker, "files")));
    js_set_text(h->drop_picker, VALUE, ""); /* So the same file can be chosen again after a failure. */
    receive(h, files);
}

/** Opens the file picker. */
static void on_choose(void *ctx, JsRef event, JsRef error)
{
    (void)event;
    (void)error;
    js_call(((Host *)ctx)->drop_picker, "click", JS_NO_ARGS);
}

/** Closes the zone. */
static void on_close(void *ctx, JsRef event, JsRef error)
{
    (void)event;
    (void)error;
    host_show(((Host *)ctx)->drop, false);
}

/** Writes what the zone takes, with a blank after each comma of the list. */
static void describe_drop(const char *accept, char *out, size_t cap)
{
    size_t used = 0;
    shimmy_format_clip(out, cap, "Drop your ");
    for (const char *at = accept; *at; ++at) {
        used = strlen(out);
        shimmy_format_clip(out + used, cap - used, *at == ',' ? "%c " : "%c", *at);
    }
    used = strlen(out);
    shimmy_format_clip(out + used, cap - used,
                       " files here, or choose them. They stay on this device and are kept between visits.");
}

JsRef host_build_drop(Host *h)
{
    JsRef card = host_card("shimmy-drop", "Add your game files");
    char text[HOST_TEXT_BYTES];
    describe_drop(h->accept, text, sizeof text);
    JsRef about = host_element("p", "");
    host_write(about, text);

    h->drop_picker = js_keep(host_element("input", ""));
    js_set_text(h->drop_picker, "type", "file");
    js_set_bool(h->drop_picker, "multiple", true);
    js_set_text(h->drop_picker, "accept", h->accept);
    host_show(h->drop_picker, false);
    js_listen(h->drop_picker, "change", (JsListen){false, JS_UNDEFINED}, (JsThen){on_picked, h});

    h->drop_progress = js_keep(host_element("progress", ""));
    js_set(h->drop_progress, "max", js_number(1));
    js_set(h->drop_progress, VALUE, js_number(0));
    host_show(h->drop_progress, false);
    h->drop_status = js_keep(host_element("p", ""));
    js_set_text(h->drop_status, "role", "status");

    JsRef choose = host_button("Choose files", (JsThen){on_choose, h});
    JsRef close = host_button("Close", (JsThen){on_close, h});
    host_append(card, JS_ARGS(about, h->drop_picker, choose, close, h->drop_progress, h->drop_status));
    return card;
}

/** Keeps an event from the canvas, and from the browser unless it is the end of a drag. */
static void take_event(JsRef event, bool prevent)
{
    if (prevent) {
        js_call(event, "preventDefault", JS_NO_ARGS);
    }
    js_call(event, "stopPropagation", JS_NO_ARGS);
}

/** Marks the zone while a drag is over it. */
static void mark_over(const Host *h, bool over)
{
    js_call(js_get(h->drop, "classList"), over ? "add" : "remove", JS_ARGS(js_text(OVER)));
}

/** Opens the zone under a drag. */
static void on_drag_over(void *ctx, JsRef event, JsRef error)
{
    Host *h = (Host *)ctx;
    (void)error;
    take_event(event, true);
    h->drop_opened = h->drop_opened || js_get_bool(h->drop, "hidden");
    host_show(h->drop, true);
    mark_over(h, true);
}

/** Closes the zone that a drag opened, once the drag leaves the game. */
static void on_drag_leave(void *ctx, JsRef event, JsRef error)
{
    Host *h = (Host *)ctx;
    (void)error;
    take_event(event, false);
    if (js_is_true(js_call(h->root, "contains", JS_ARGS(js_get(event, "relatedTarget"))))) {
        return;
    }
    mark_over(h, false);
    if (h->drop_opened) {
        host_show(h->drop, false);
    }
    h->drop_opened = false;
}

/** Takes the dropped files. */
static void on_drop(void *ctx, JsRef event, JsRef error)
{
    Host *h = (Host *)ctx;
    (void)error;
    take_event(event, true);
    mark_over(h, false);
    h->drop_opened = false;
    receive(h, js_get(js_get(event, "dataTransfer"), "files"));
}

/** Hears drags before the canvas does. SDL would read each dropped file whole into memory. */
static void watch_drops(Host *h)
{
    JsListen first = {true, js_get(h->ending, "signal")};
    js_listen(h->root, "dragenter", first, (JsThen){on_drag_over, h});
    js_listen(h->root, "dragover", first, (JsThen){on_drag_over, h});
    js_listen(h->root, "dragleave", first, (JsThen){on_drag_leave, h});
    js_listen(h->root, "drop", first, (JsThen){on_drop, h});
}

static void on_inbox_name(void *ctx, JsRef item, JsRef error);

/** Asks for the next name in the inbox. */
static void next_name(Host *h)
{
    js_async(h->inbox_names, "next", JS_NO_ARGS, (JsThen){on_inbox_name, h});
}

/** Goes on after an unfinished file is gone. One that another tab still writes stays. */
static void on_removed(void *ctx, JsRef value, JsRef error)
{
    Host *h = (Host *)ctx;
    (void)value;
    char *name = error ? js_get_text(error, "name") : NULL;
    bool busy = name && strcmp(name, "NoModificationAllowedError") == 0;
    free(name);
    if (error && !busy) {
        host_start_failed(h, error);
        return;
    }
    next_name(h);
}

/** Tells whether a file is one whose page closed half way. */
static bool is_partial(const char *name)
{
    size_t length = strlen(name);
    size_t tail = sizeof PARTIAL - 1;
    return length >= tail && strcmp(name + (length - tail), PARTIAL) == 0;
}

/** Opens the zone when the inbox holds no file yet. */
static void inbox_is_read(Host *h)
{
    js_drop(&h->inbox_names);
    js_drop(&h->inbox);
    if (h->running) {
        watch_drops(h);
        host_show(h->drop, h->inbox_ready == 0);
    }
    host_start_done(h);
}

/** Counts a finished file and removes an unfinished one. */
static void on_inbox_name(void *ctx, JsRef item, JsRef error)
{
    Host *h = (Host *)ctx;
    if (error) {
        host_start_failed(h, error);
        return;
    }
    if (js_get_bool(item, "done")) {
        inbox_is_read(h);
        return;
    }
    JsRef entry = js_get(item, VALUE);
    char *name = js_to_text(entry);
    bool partial = name && is_partial(name);
    free(name);
    if (partial) {
        js_async(h->inbox, "removeEntry", JS_ARGS(entry), (JsThen){on_removed, h});
        return;
    }
    h->inbox_ready += 1;
    next_name(h);
}

/** Lists the inbox folder. */
static void on_inbox(void *ctx, JsRef folder, JsRef error)
{
    Host *h = (Host *)ctx;
    if (error) {
        host_start_failed(h, error);
        return;
    }
    h->inbox = js_keep(folder);
    h->inbox_names = js_keep(js_call(folder, "keys", JS_NO_ARGS));
    next_name(h);
}

/** Opens the inbox folder. */
static void on_storage(void *ctx, JsRef folder, JsRef error)
{
    Host *h = (Host *)ctx;
    if (error) {
        host_start_failed(h, error);
        return;
    }
    js_async(folder, "getDirectoryHandle", JS_ARGS(js_text(INBOX)), (JsThen){on_inbox, h});
}

void host_open_inbox(Host *h)
{
    JsRef storage = js_get(js_get(js_global(), "navigator"), "storage");
    js_async(storage, "getDirectory", JS_NO_ARGS, (JsThen){on_storage, h});
}
