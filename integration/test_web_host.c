/* SPDX-License-Identifier: MIT */
/* The page host in a real browser: sizes, keys, files, saves and the card that says why a game stopped.
 * Every case mounts a host of its own from the bundled module. The game is a stand-in that lives in this
 * program, and so is its file system. CI starts it through emrun, which reports the exit code. */
#include "js.h"
#include "shimmy_format.h"

#include <emscripten.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/** The stand-in game: a module whose only call is into this program. */
static const char GAME[] = "data:text/javascript,export default (module) => globalThis.runGame(module)";

enum { SCRIPT_MS = 5, WAIT_TRIES = 400, NAME_BYTES = 64, FILE_BYTES = 64, FILES_MAX = 4 };

/** A file the stand-in file system holds. */
typedef struct {
    char path[NAME_BYTES];
    char bytes[FILE_BYTES];
    int size;
    bool used;
} StoredFile;

/** One case: what it mounts, and the steps it takes. A step answers false until it can go on. */
typedef struct {
    const char *name;
    void (*mount)(JsRef options);
    bool (*const *steps)(void);
} Case;

/** Everything one case sees. */
static struct {
    JsRef library;   /* the bundled host module */
    JsRef container; /* kept */
    JsRef host;      /* kept: the mounted host */
    JsRef game;      /* kept: the module object the game got */
    JsRef found;     /* kept: the device or file list of the case */
    StoredFile files[FILES_MAX];
    int space;
    int writes;
    int uploads;
    double upload_size;
    char upload_path[NAME_BYTES];
    int resizes;
    int width;
    int height;
    int answers; /* promises of the host that resolved */
    char refusal[256];
    bool zip_read;
    int case_index;
    int step;
    int tries;
    int failures;
} t;

static void expect(bool held, const char *what)
{
    if (!held) {
        (void)printf("page host test failed: %s\n", what);
        t.failures++;
    }
}

/* ---- the page ---- */

static JsRef document(void)
{
    return js_get(js_global(), "document");
}

/* ---- the storage of the browser ---- */

/** Fills the storage of this origin with two saves and an unfinished upload. */
EM_JS(void, prepare_storage, (JsThen then), {
    Module["js"].settle((async () => {
        const root = await navigator.storage.getDirectory();
        const names = [];
        for await (const name of root.keys())
            names.push(name);
        for (const name of names)
            await root.removeEntry(name, { recursive: true });
        const write = async (folder, name, text) => {
            const file = await folder.getFileHandle(name, { create: true });
            const stream = await file.createWritable();
            await stream.write(text);
            await stream.close();
        };
        const inbox = await root.getDirectoryHandle("inbox", { create: true });
        const slot = await root.getDirectoryHandle("slot", { create: true });
        await write(root, "settings", "count=7");
        await write(slot, "one", "first slot");
        await write(inbox, "cut.bin.part", "x");
    })(), then);
})

/** Looks for the unfinished upload. It fails when the file is gone. */
EM_JS(void, open_leftover, (JsThen then), {
    Module["js"].settle((async () => {
        const root = await navigator.storage.getDirectory();
        const inbox = await root.getDirectoryHandle("inbox");
        await inbox.getFileHandle("cut.bin.part");
    })(), then);
})

/** Puts a finished upload into the inbox. */
EM_JS(void, add_upload, (JsThen then), {
    Module["js"].settle((async () => {
        const root = await navigator.storage.getDirectory();
        const inbox = await root.getDirectoryHandle("inbox");
        await inbox.getFileHandle("old.bin", { create: true });
    })(), then);
})

static void on_filled(void *ctx, JsRef value, JsRef error)
{
    (void)ctx;
    (void)value;
    expect(!error, "the inbox gets a file");
    t.answers++;
}

/* ---- elements and events ---- */

/** Finds an element of the container by selector. */
static JsRef find(const char *selector)
{
    return js_call(t.container, "querySelector", JS_ARGS(js_text(selector)));
}

static JsRef canvas(void)
{
    return find("canvas");
}

/** Finds a button by its text. */
static JsRef button(const char *text)
{
    JsRef all = js_call(t.container, "querySelectorAll", JS_ARGS(js_text("button")));
    int count = (int)js_get_number(all, "length");
    for (int i = 0; i < count; ++i) {
        if (js_same(js_get(js_item(all, i), "textContent"), js_text(text))) {
            return js_item(all, i);
        }
    }
    return JS_UNDEFINED;
}

static bool is_hidden(const char *selector)
{
    return js_get_bool(find(selector), "hidden");
}

static bool shows(const char *selector, const char *words)
{
    char *text = js_get_text(find(selector), "textContent");
    bool has = text && strstr(text, words) != NULL;
    free(text);
    return has && !is_hidden(selector);
}

/** Makes an event that bubbles and can be prevented. */
static JsRef make_event(const char *class_name, const char *type, JsRef options)
{
    js_set_bool(options, "bubbles", true);
    js_set_bool(options, "cancelable", true);
    return js_new(class_name, JS_ARGS(js_text(type), options));
}

/** Fires an event. Answers whether the page let it be. */
static bool fire(JsRef target, const char *class_name, const char *type, JsRef options)
{
    return js_is_true(js_call(target, "dispatchEvent", JS_ARGS(make_event(class_name, type, options))));
}

static JsRef make_file(const char *text, const char *name)
{
    return js_new("File", JS_ARGS(js_array(JS_ARGS(js_text(text))), js_text(name)));
}

/** Makes the data of a drop or of a picker. */
static JsRef make_transfer(JsRef file)
{
    JsRef transfer = js_new("DataTransfer", JS_NO_ARGS);
    js_call(js_get(transfer, "items"), "add", JS_ARGS(file));
    return transfer;
}

/** Picks a file in the drop zone, as the player does. */
static void pick(JsRef file)
{
    JsRef picker = find("input");
    js_set(picker, "files", js_get(make_transfer(file), "files"));
    fire(picker, "Event", "change", js_object());
}

/* ---- the stand-in file system and game ---- */

static StoredFile *stored(const char *path)
{
    for (int i = 0; i < FILES_MAX; ++i) {
        if (t.files[i].used && strcmp(t.files[i].path, path) == 0) {
            return &t.files[i];
        }
    }
    return NULL;
}

static int stored_count(void)
{
    int count = 0;
    for (int i = 0; i < FILES_MAX; ++i) {
        count += t.files[i].used;
    }
    return count;
}

static void copy_text(char *out, size_t cap, JsRef value)
{
    char *text = js_to_text(value);
    shimmy_format_clip(out, cap, "%s", text ? text : "");
    free(text);
}

static void fs_open(void *ctx, JsRef args, JsRef error)
{
    (void)ctx;
    (void)error;
    char path[NAME_BYTES];
    copy_text(path, sizeof path, js_item(args, 0));
    int at = 0;
    while (at < FILES_MAX - 1 && t.files[at].used && strcmp(t.files[at].path, path) != 0) {
        ++at;
    }
    t.files[at] = (StoredFile){.used = true};
    memcpy(t.files[at].path, path, sizeof path);
    js_return(js_number(at));
}

static void fs_write(void *ctx, JsRef args, JsRef error)
{
    (void)ctx;
    (void)error;
    StoredFile *file = &t.files[(int)js_to_number(js_item(args, 0))];
    int length = (int)js_to_number(js_item(args, 3));
    int position = (int)js_to_number(js_item(args, 4));
    if (position + length > t.space) {
        js_return(js_number(0));
        return;
    }
    js_read(js_item(args, 1), 0, (uint8_t *)file->bytes + position, (size_t)length);
    file->size = position + length;
    t.writes = t.writes * 10 + length;
    js_return(js_number(length));
}

static void fs_close(void *ctx, JsRef args, JsRef error)
{
    (void)ctx;
    (void)args;
    (void)error;
}

static void fs_unlink(void *ctx, JsRef args, JsRef error)
{
    (void)ctx;
    (void)error;
    char path[NAME_BYTES];
    copy_text(path, sizeof path, js_item(args, 0));
    StoredFile *file = stored(path);
    if (file) {
        file->used = false;
    }
}

static void fs_rename(void *ctx, JsRef args, JsRef error)
{
    (void)ctx;
    (void)error;
    char from[NAME_BYTES];
    char to[NAME_BYTES];
    copy_text(from, sizeof from, js_item(args, 0));
    copy_text(to, sizeof to, js_item(args, 1));
    StoredFile *old = stored(to);
    if (old) {
        old->used = false;
    }
    StoredFile *file = stored(from);
    if (file) {
        memcpy(file->path, to, sizeof to);
    }
}

static void on_resized(void *ctx, JsRef args, JsRef error)
{
    (void)ctx;
    (void)error;
    t.resizes++;
    t.width = (int)js_to_number(js_item(args, 0));
    t.height = (int)js_to_number(js_item(args, 1));
}

static void on_ccall(void *ctx, JsRef args, JsRef error)
{
    (void)ctx;
    (void)error;
    JsRef values = js_item(args, 3);
    t.uploads += js_same(js_item(args, 0), js_text("shimmy_files_upload_done"));
    copy_text(t.upload_path, sizeof t.upload_path, js_item(values, 0));
    t.upload_size = js_to_number(js_item(values, 1));
}

/** What the game of a page does when it starts: run the hooks and mount the storage. */
static void run_game(void *ctx, JsRef args, JsRef error)
{
    (void)ctx;
    (void)error;
    JsRef module = js_item(args, 0);
    t.game = js_keep(module);
    static const struct {
        const char *name;
        JsCallback run;
    } calls[] = {{"open", fs_open}, {"write", fs_write}, {"close", fs_close}, {"unlink", fs_unlink}, {"rename", fs_rename}};
    JsRef fs = js_object();
    for (size_t i = 0; i < sizeof calls / sizeof calls[0]; ++i) {
        js_set(fs, calls[i].name, js_function((JsThen){calls[i].run, NULL}));
    }
    js_set(module, "FS", fs);
    js_set(module, "ENV", js_object());
    js_set(module, "_shimmy_video_host_resized", js_function((JsThen){on_resized, NULL}));
    js_set(module, "ccall", js_function((JsThen){on_ccall, NULL}));
    js_call(js_get(module, "preRun"), "0", JS_NO_ARGS);
    js_call(module, "shimmyPersistMounted", JS_ARGS(js_text("/persist")));
}

/* ---- mounting ---- */

static void on_answer(void *ctx, JsRef value, JsRef error)
{
    (void)ctx;
    (void)value;
    if (error) {
        copy_text(t.refusal, sizeof t.refusal, error);
    } else {
        t.answers++;
    }
}

/** Waits for a promise of the host. on_answer counts it. */
static void await(JsRef promise)
{
    js_async(promise, "then", JS_NO_ARGS, (JsThen){on_answer, NULL});
}

static void on_mounted(void *ctx, JsRef host, JsRef error)
{
    (void)ctx;
    if (error) {
        copy_text(t.refusal, sizeof t.refusal, error);
        return;
    }
    t.host = js_keep(host);
    await(js_get(host, "started"));
}

/** Options with an inbox that streams four bytes at a time and draws with WebGL2. */
static JsRef base_options(void)
{
    JsRef options = js_object();
    js_set_text(options, "module", GAME);
    js_set_text(options, "title", "Smoke");
    js_set(options, "graphics", js_array(JS_ARGS(js_text("webgl2"))));
    return options;
}

static void with_inbox(JsRef options)
{
    JsRef inbox = js_object();
    js_set_text(inbox, "accept", ".bin");
    js_set(inbox, "chunkBytes", js_number(4));
    js_set(options, "inbox", inbox);
}

static void mount_plain(JsRef options)
{
    (void)options;
}

static void mount_page_keys(JsRef options)
{
    js_set_text(options, "keyboard", "page");
}

static void mount_unknown(JsRef options)
{
    js_set_text(options, "colour", "red");
}

/* ---- steps ---- */

static bool started(void)
{
    return t.answers == 1;
}

static bool sizes_follow(void)
{
    if (t.resizes == 0) {
        return false;
    }
    expect(t.width == 320 && t.height == 240, "the game hears the size of its container");
    js_set_text(js_get(t.container, "style"), "width", "200px");
    t.resizes = 0;
    return true;
}

static bool sizes_stop(void)
{
    if (t.resizes == 0) {
        return false;
    }
    expect(t.width < 320, "the game hears a new size");
    js_call(t.game, "onExit", JS_NO_ARGS);
    t.resizes = 0;
    js_set_text(js_get(t.container, "style"), "width", "100px");
    return true;
}

static bool sizes_stopped(void)
{
    if (t.tries < 20) {
        return false;
    }
    expect(t.resizes == 0, "a game that ended hears no size");
    return true;
}

static bool keys_of_canvas(void)
{
    JsRef env = js_get(t.game, "ENV");
    JsRef selector = js_call(js_text("#"), "concat", JS_ARGS(js_get(canvas(), "id")));
    expect(js_same(js_get(env, "SDL_EMSCRIPTEN_CANVAS_SELECTOR"), selector), "SDL finds the canvas");
    expect(js_same(js_get(env, "SDL_EMSCRIPTEN_KEYBOARD_ELEMENT"), selector), "an embedded game hears its canvas");
    expect(js_get_number(canvas(), "tabIndex") == 0, "the canvas takes the focus");
    expect(!js_same(js_get(document(), "activeElement"), canvas()), "the host does not take the focus by itself");
    fire(canvas(), "PointerEvent", "pointerdown", js_object());
    expect(js_same(js_get(document(), "activeElement"), canvas()), "a click gives the canvas the keys");
    expect(!fire(canvas(), "MouseEvent", "contextmenu", js_object()), "the browser menu stays away");
    return true;
}

static bool keys_of_page(void)
{
    expect(js_same(js_get(js_get(t.game, "ENV"), "SDL_EMSCRIPTEN_KEYBOARD_ELEMENT"), js_text("#window")),
           "a page of its own sends every key");
    expect(js_get_number(canvas(), "tabIndex") == -1, "its canvas is no tab stop");
    return true;
}

static void count_key(void *ctx, JsRef event, JsRef error)
{
    (void)event;
    (void)error;
    ++*(int *)ctx;
}

static bool card_keeps_keys(void)
{
    static int heard;
    js_listen(document(), "keydown", (JsListen){false, JS_UNDEFINED}, (JsThen){count_key, &heard});
    fire(button("Choose files"), "KeyboardEvent", "keydown", js_object());
    expect(heard == 0, "a key pressed on a card stays there");
    fire(canvas(), "KeyboardEvent", "keydown", js_object());
    expect(heard == 1, "a key pressed on the canvas reaches the page");
    return true;
}

static bool pick_first(void)
{
    expect(!is_hidden(".shimmy-drop"), "an empty inbox shows the zone");
    pick(make_file("0123456789", "big.bin"));
    return true;
}

static bool pick_again(void)
{
    if (t.uploads != 1 || !is_hidden(".shimmy-drop")) {
        return false;
    }
    const StoredFile *file = stored("/persist/inbox/big.bin");
    expect(file && file->size == 10 && memcmp(file->bytes, "0123456789", 10) == 0, "three chunks arrive whole");
    expect(t.writes == 442, "the chunks have the size of the option");
    expect(strcmp(t.upload_path, "/persist/inbox/big.bin") == 0 && t.upload_size == 10, "the game hears of the file");
    expect(stored_count() == 1, "no unfinished file stays");
    char *value = js_get_text(find("input"), "value");
    expect(value && value[0] == '\0', "the picker is empty again");
    free(value);
    pick(make_file("0123456789", "big.bin"));
    return true;
}

static bool picked_twice(void)
{
    if (t.uploads != 2) {
        return false;
    }
    expect(stored_count() == 1, "the second one takes the place of the first");
    return true;
}

static bool pick_other_type(void)
{
    pick(make_file("no", "notes.txt"));
    return true;
}

static bool type_refused(void)
{
    if (!shows(".shimmy-drop", "notes.txt is not a .bin file.")) {
        return false;
    }
    expect(stored_count() == 0 && t.uploads == 0, "nothing of a refused file is written");
    return true;
}

static bool add_too_large(void)
{
    t.space = 8;
    JsRef files = js_array(JS_ARGS(make_file("0123456789", "big.bin")));
    await(js_call(t.host, "addFiles", JS_ARGS(files)));
    return true;
}

static bool space_refused(void)
{
    if (!t.refusal[0]) {
        return false;
    }
    expect(strstr(t.refusal, "big.bin does not fit") != NULL, "a full storage is named");
    expect(stored_count() == 0 && t.uploads == 0, "a file that does not fit leaves nothing");
    return true;
}

static bool drag(const char *type, JsRef options)
{
    return fire(canvas(), "DragEvent", type, options);
}

static bool drags_open_and_close(void)
{
    js_call(button("Close"), "click", JS_NO_ARGS);
    expect(is_hidden(".shimmy-drop"), "the player can close the zone");
    expect(!drag("dragenter", js_object()) && !is_hidden(".shimmy-drop"), "a drag opens it");
    JsRef inside = js_object();
    js_set(inside, "relatedTarget", canvas());
    drag("dragleave", inside);
    expect(!is_hidden(".shimmy-drop"), "a drag inside the game keeps it open");
    drag("dragleave", js_object());
    expect(is_hidden(".shimmy-drop"), "a drag that leaves closes the zone it opened");
    return true;
}

static bool drop_file(void)
{
    static int heard;
    js_listen(canvas(), "drop", (JsListen){false, JS_UNDEFINED}, (JsThen){count_key, &heard});
    JsRef options = js_object();
    js_set(options, "dataTransfer", make_transfer(make_file("dropped", "drop.bin")));
    expect(!drag("drop", options), "the browser does not open the file");
    expect(heard == 0, "the canvas never hears the drop");
    return true;
}

static bool dropped(void)
{
    if (t.uploads != 1 || !is_hidden(".shimmy-drop")) {
        return false;
    }
    expect(strcmp(t.upload_path, "/persist/inbox/drop.bin") == 0, "a dropped file reaches the inbox");
    return true;
}

static bool add_without_inbox(void)
{
    expect(!js_is_true(find(".shimmy-drop")), "a game without an inbox has no zone");
    await(js_call(t.host, "addFiles", JS_ARGS(js_array(JS_ARGS(make_file("x", "x.bin"))))));
    return true;
}

static bool inbox_refused(void)
{
    if (!t.refusal[0]) {
        return false;
    }
    expect(strstr(t.refusal, "no inbox") != NULL, "the missing inbox is named");
    return true;
}

/** Tells whether the zip holds a text. */
static bool zip_has(const uint8_t *zip, size_t size, const char *text)
{
    size_t length = strlen(text);
    for (size_t i = 0; i + length <= size; ++i) {
        if (memcmp(zip + i, text, length) == 0) {
            return true;
        }
    }
    return false;
}

static uint32_t read_le32(const uint8_t *at)
{
    return (uint32_t)at[0] | (uint32_t)at[1] << 8 | (uint32_t)at[2] << 16 | (uint32_t)at[3] << 24;
}

/** Judges the bytes of the zip. */
static void on_zip(void *ctx, JsRef buffer, JsRef error)
{
    static uint8_t zip[2048];
    (void)ctx;
    expect(!error, "the zip can be read");
    size_t size = js_read(js_new("Uint8Array", JS_ARGS(buffer)), 0, zip, sizeof zip);
    expect(size > 22 && size < sizeof zip && memcmp(zip, "PK\x03\x04", 4) == 0, "the download is a zip");
    if (size > 22) {
        const uint8_t *end = zip + size - 22;
        expect(read_le32(end) == 0x06054b50u && end[8] == 2, "the zip ends with a directory of two files");
        expect(read_le32(end + 12) + read_le32(end + 16) + 22 == size, "the directory lies where the end says");
    }
    expect(zip_has(zip, size, "settingscount=7"), "a file at the top is stored");
    expect(zip_has(zip, size, "slot/onefirst slot"), "a file in a folder has its path");
    expect(!zip_has(zip, size, "old.bin"), "the inbox stays out");
    t.zip_read = true;
}

/** Takes the zip where the host hands it to the browser, so nothing is downloaded. */
static void catch_zip(void *ctx, JsRef args, JsRef error)
{
    (void)ctx;
    (void)error;
    js_async(js_item(args, 0), "arrayBuffer", JS_NO_ARGS, (JsThen){on_zip, NULL});
    js_return(js_text("data:,"));
}

static bool fill_inbox(void)
{
    add_upload((JsThen){on_filled, NULL});
    return true;
}

static bool export_saves(void)
{
    if (t.answers != 2) {
        return false;
    }
    js_set(js_get(js_global(), "URL"), "createObjectURL", js_function((JsThen){catch_zip, NULL}));
    await(js_call(t.host, "exportSaves", JS_NO_ARGS));
    return true;
}

static bool saves_exported(void)
{
    return t.zip_read && t.answers == 3;
}

static bool page_error(const char *file, const char *message)
{
    JsRef options = js_object();
    js_set_text(options, "filename", file);
    js_set_text(options, "message", message);
    fire(js_global(), "ErrorEvent", "error", options);
    return is_hidden(".shimmy-crash");
}

static bool errors_are_told_apart(void)
{
    expect(page_error("http://outer.test/app", "outer"), "an error of the outer page is not the game's");
    expect(!page_error(GAME, "bad index"), "an error of the game stops it");
    expect(shows(".shimmy-crash", "bad index"), "the card names the error");
    return true;
}

static bool abort_shows_card(void)
{
    expect(is_hidden(".shimmy-drop"), "an inbox that holds a file keeps the zone closed");
    js_call(t.game, "print", JS_ARGS(js_text("Loading level 3")));
    js_call(t.game, "onAbort", JS_ARGS(js_text("native code called abort()")));
    expect(shows(".shimmy-crash", "The program aborted. native code called abort()"), "the card names the abort");
    expect(shows(".shimmy-crash", "Loading level 3"), "the card holds the last lines");
    expect(!js_get_bool(button("Download saves"), "hidden"), "the saves stay in reach");
    expect(js_same(js_get(document(), "activeElement"), button("Reload")), "the reload button has the focus");
    expect(is_hidden(".shimmy-drop"), "the zone is gone");
    return true;
}

static bool lost_context_shows_card(void)
{
    expect(js_same(js_get(t.host, "graphics"), js_text("webgl2")), "the host names its graphics");
    expect(!js_get_bool(t.game, "preinitializedWebGPUDevice"), "WebGL2 brings no device");
    fire(canvas(), "Event", "webglcontextlost", js_object());
    expect(shows(".shimmy-crash", "graphics context was lost"), "a lost context stops the game");
    return true;
}

static bool unknown_option_refused(void)
{
    if (!t.refusal[0]) {
        return false;
    }
    expect(strstr(t.refusal, "options takes module") != NULL, "an unknown option is refused");
    expect(t.game == JS_UNDEFINED, "no game starts");
    return true;
}

/* ---- WebGPU, on a stand-in that this program gives the browser ---- */

static void request_adapter(void *ctx, JsRef args, JsRef error)
{
    (void)ctx;
    (void)args;
    (void)error;
    JsRef lost = js_deferred();
    t.found = js_keep(lost);
    JsRef device = js_object();
    js_set(device, "lost", js_get(lost, "promise"));
    JsRef adapter = js_object();
    js_set(adapter, "device", device);
    js_return(adapter);
}

static void give_device(void *ctx, JsRef args, JsRef error)
{
    (void)ctx;
    (void)error;
    js_return(js_get(js_item(args, 0), "device"));
}

static void mount_webgpu(JsRef options)
{
    JsRef gpu = js_object();
    js_set(gpu, "requestAdapter", js_function((JsThen){request_adapter, NULL}));
    JsRef property = js_object();
    js_set(property, "value", gpu);
    js_set_bool(property, "configurable", true);
    JsRef navigator = js_get(js_global(), "navigator");
    js_call(js_get(js_global(), "Object"), "defineProperty", JS_ARGS(navigator, js_text("gpu"), property));
    js_set(options, "graphics", js_array(JS_ARGS(js_text("webgpu"), js_text("webgl2"))));
    js_set(options, "requestDevice", js_function((JsThen){give_device, NULL}));
}

static bool lose_device(void)
{
    expect(js_same(js_get(t.host, "graphics"), js_text("webgpu")), "WebGPU comes first");
    expect(js_get_bool(t.game, "preinitializedWebGPUDevice"), "the game gets the open device");
    JsRef info = js_object();
    js_set_text(info, "reason", "unknown");
    js_set_text(info, "message", "driver reset");
    js_call(t.found, "resolve", JS_ARGS(info));
    return true;
}

static bool device_lost(void)
{
    return shows(".shimmy-crash", "The graphics device was lost. driver reset");
}

static void mount_no_adapter(JsRef options)
{
    mount_webgpu(options);
    JsRef gpu = js_get(js_get(js_global(), "navigator"), "gpu");
    js_set(gpu, "requestAdapter", js_function((JsThen){fs_close, NULL}));
}

static bool webgl2_follows(void)
{
    expect(js_same(js_get(t.host, "graphics"), js_text("webgl2")), "WebGL2 follows when WebGPU has no adapter");
    return true;
}

/* ---- what an earlier visit left ---- */

static void on_leftovers(void *ctx, JsRef value, JsRef error)
{
    (void)ctx;
    (void)value;
    expect(error != JS_UNDEFINED, "an unfinished file is gone after the next visit");
    t.answers++;
}

static bool look_for_leftovers(void)
{
    open_leftover((JsThen){on_leftovers, NULL});
    return true;
}

static bool leftovers_gone(void)
{
    return t.answers == 2;
}

/* ---- the run ---- */

#define STEPS(...) ((bool (*const[])(void)){started, __VA_ARGS__, NULL})

static const Case CASES[] = {
    {"unfinished files", with_inbox, STEPS(look_for_leftovers, leftovers_gone)},
    {"sizes", mount_plain, STEPS(sizes_follow, sizes_stop, sizes_stopped)},
    {"canvas keys", mount_plain, STEPS(keys_of_canvas)},
    {"page keys", mount_page_keys, STEPS(keys_of_page)},
    {"card keys", with_inbox, STEPS(card_keeps_keys)},
    {"picked files", with_inbox, STEPS(pick_first, pick_again, picked_twice)},
    {"another type", with_inbox, STEPS(pick_other_type, type_refused)},
    {"no space", with_inbox, STEPS(add_too_large, space_refused)},
    {"drags", with_inbox, STEPS(drags_open_and_close, drop_file, dropped)},
    {"no inbox", mount_plain, STEPS(add_without_inbox, inbox_refused)},
    {"saves", with_inbox, STEPS(fill_inbox, export_saves, saves_exported)},
    {"page errors", mount_plain, STEPS(errors_are_told_apart)},
    {"abort", with_inbox, STEPS(abort_shows_card)},
    {"lost context", mount_plain, STEPS(lost_context_shows_card)},
    {"unknown option", mount_unknown, (bool (*const[])(void)){unknown_option_refused, NULL}},
    {"lost device", mount_webgpu, STEPS(lose_device, device_lost)},
    {"no adapter", mount_no_adapter, STEPS(webgl2_follows)},
};

static const int CASE_COUNT = (int)(sizeof CASES / sizeof CASES[0]);

/** Mounts the host of the current case in a container of its own. */
static void begin_case(void)
{
    const Case *now = &CASES[t.case_index];
    t.container = js_keep(js_call(document(), "createElement", JS_ARGS(js_text("div"))));
    js_set_text(js_get(t.container, "style"), "cssText", "width: 320px; height: 240px");
    js_call(js_get(document(), "body"), "append", JS_ARGS(t.container));
    JsRef options = base_options();
    now->mount(options);
    JsRef module = js_object();
    js_set(module, "container", t.container);
    js_set(module, "options", options);
    js_async(t.library, "default", JS_ARGS(module), (JsThen){on_mounted, NULL});
}

/** Takes the page of the case away and clears what it left. */
static void end_case(void)
{
    if (t.game && is_hidden(".shimmy-crash")) {
        js_call(t.game, "onExit", JS_NO_ARGS);
    }
    js_call(t.container, "remove", JS_NO_ARGS);
    js_drop(&t.container);
    js_drop(&t.host);
    js_drop(&t.game);
    js_drop(&t.found);
    memset(t.files, 0, sizeof t.files);
    t.space = FILE_BYTES;
    t.writes = t.uploads = t.resizes = t.answers = t.step = t.tries = 0;
    t.refusal[0] = '\0';
    t.zip_read = false;
    t.case_index++;
}

static void on_tick(void *ctx, JsRef args, JsRef error);

static void later(void)
{
    js_call(js_global(), "setTimeout", JS_ARGS(js_function((JsThen){on_tick, NULL}), js_number(SCRIPT_MS)));
}

/** Runs the next step of the case, or the next case. */
static void on_tick(void *ctx, JsRef args, JsRef error)
{
    (void)ctx;
    (void)args;
    (void)error;
    const Case *now = &CASES[t.case_index];
    if (now->steps[t.step]()) {
        t.step++;
        t.tries = 0;
    } else if (++t.tries > WAIT_TRIES) {
        (void)printf("page host test failed: %s waits at step %d, last refusal: %s\n", now->name, t.step, t.refusal);
        t.failures++;
        t.step = -1;
    }
    bool over = t.step < 0 || !now->steps[t.step];
    if (over) {
        end_case();
        if (t.case_index == CASE_COUNT) {
            (void)printf("page host: %d cases, %d failures\n", CASE_COUNT, t.failures);
            emscripten_force_exit(t.failures ? 1 : 0);
        }
        begin_case();
    }
    later();
}

/** Starts the first case. */
static void on_storage_ready(void *ctx, JsRef value, JsRef error)
{
    (void)ctx;
    (void)value;
    expect(!error, "the browser storage is prepared");
    t.space = FILE_BYTES;
    begin_case();
    later();
}

/** Prepares the storage once the host module is there. */
static void on_library(void *ctx, JsRef library, JsRef error)
{
    (void)ctx;
    if (error) {
        (void)printf("page host test failed: the host module does not load\n");
        emscripten_force_exit(1);
    }
    t.library = js_keep(library);
    prepare_storage((JsThen){on_storage_ready, NULL});
}

static void start(void *ctx, JsRef value, JsRef error)
{
    (void)ctx;
    (void)value;
    (void)error;
    js_set(js_global(), "runGame", js_function((JsThen){run_game, NULL}));
    JsRef base = js_get(document(), "baseURI");
    JsRef address = js_new("URL", JS_ARGS(js_text("./shimmy-host.mjs"), base));
    char *text = js_get_text(address, "href");
    js_import(text, (JsThen){on_library, NULL});
    free(text);
}

int main(void)
{
    js_enter((JsThen){start, NULL});
    emscripten_exit_with_live_runtime(); /* The cases run in timers and end the program themselves. */
}
