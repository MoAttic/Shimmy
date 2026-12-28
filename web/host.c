/* SPDX-License-Identifier: MIT */
/* The browser host of a game built on the Shimmy runtime. Emscripten builds it into the module
 * shimmy-host.mjs. The bundled page uses it, and so does any other page that embeds a game. The page
 * calls the module with a container and the options, see docs/Browser.md. The container needs a size of its own. The host fills it with a canvas and its cards. "started"
 * resolves once the game runs. It rejects, and the container shows why, when the page cannot run it.
 * The host has canvas, graphics, addFiles(files) and exportSaves(). */
#include "host.h"

#include "shimmy_format.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/** Every option a page may set. */
static const char *const OPTIONS[] = {"module", "title", "graphics", "requestDevice", "inbox", "keyboard"};

/** The graphics APIs, by the names pages use. */
static const char WEBGPU[] = "webgpu";
static const char WEBGL2[] = "webgl2";

/** Names that stand in the options, in the game and in the host. */
static const char GRAPHICS[] = "graphics";
static const char MODULE[] = "module";
static const char CANVAS[] = "canvas";

static void next_graphics(Host *h);

void host_message(JsRef reason, char *out, size_t cap)
{
    char *message = js_get_text(reason, "message");
    if (!message || !message[0]) {
        free(message);
        message = js_to_text(reason);
    }
    shimmy_format_clip(out, cap, "%s", message ? message : "undefined");
    free(message);
}

void host_remember(Host *h, const char *line)
{
    host_log_add(&h->log, line);
}

/** Writes a line to the console. */
static void print(const char *method, const char *line)
{
    js_call(js_get(js_global(), "console"), method, JS_ARGS(js_text(line)));
}

void host_note(Host *h, const char *line)
{
    host_remember(h, line);
    print("info", line);
}

void host_note_error(Host *h, JsRef error)
{
    char text[HOST_TEXT_BYTES];
    host_message(error, text, sizeof text);
    host_note(h, text);
}

void host_stop(Host *h)
{
    h->running = false;
    js_call(h->ending, "abort", JS_NO_ARGS);
    if (h->observer) {
        js_call(h->observer, "disconnect", JS_NO_ARGS);
        js_drop(&h->observer);
    }
}

void host_fail(Host *h, const char *message)
{
    if (h->crashed) {
        return;
    }
    h->crashed = true;
    host_stop(h);
    host_show_crash(h, message);
}

void host_start_failed(Host *h, JsRef error)
{
    char text[HOST_TEXT_BYTES];
    host_message(error, text, sizeof text);
    host_fail(h, text);
    js_call(h->started, "reject", JS_ARGS(error));
}

void host_start_done(Host *h)
{
    js_call(h->started, "resolve", JS_NO_ARGS);
}

/** Ends the start with a reason for the player. */
static void refuse(Host *h, const char *reason)
{
    host_start_failed(h, js_error(reason));
}

/** Tells whether a place names a file of the game. */
static bool is_ours(const Host *h, JsRef place)
{
    char *text = js_to_text(place);
    size_t stem = strlen(h->address);
    static const char ending[] = "mjs";
    size_t tail = sizeof ending - 1;
    if (stem > tail && strcmp(h->address + (stem - tail), ending) == 0) {
        stem -= tail; /* The program and its workers share all but the ending. */
    }
    bool ours = false;
    for (const char *at = text; at && *at && !ours; ++at) {
        ours = strncmp(at, h->address, stem) == 0;
    }
    free(text);
    return ours;
}

/** Ends the game on an error out of its own files. An outer page keeps its own errors. */
static void on_page_error(void *ctx, JsRef event, JsRef error)
{
    Host *h = (Host *)ctx;
    (void)error;
    if (is_ours(h, js_get(event, "filename")) || is_ours(h, js_get(js_get(event, "error"), "stack"))) {
        char text[HOST_TEXT_BYTES];
        host_message(event, text, sizeof text);
        host_fail(h, text);
    }
}

/** Ends the game on a promise of its own that failed. */
static void on_page_rejection(void *ctx, JsRef event, JsRef error)
{
    Host *h = (Host *)ctx;
    (void)error;
    JsRef reason = js_get(event, "reason");
    if (is_ours(h, js_get(reason, "stack"))) {
        char text[HOST_TEXT_BYTES];
        host_message(reason, text, sizeof text);
        host_fail(h, text);
    }
}

/** Keeps the browser menu off the canvas. */
static void on_context_menu(void *ctx, JsRef event, JsRef error)
{
    (void)ctx;
    (void)error;
    js_call(event, "preventDefault", JS_NO_ARGS);
}

/** Gives the canvas the keys. */
static void on_pointer_down(void *ctx, JsRef event, JsRef error)
{
    (void)event;
    (void)error;
    JsRef options = js_object();
    js_set_bool(options, "preventScroll", true);
    js_call(((const Host *)ctx)->canvas, "focus", JS_ARGS(options));
}

/** Ends the game when the WebGPU device goes away. */
static void on_device_lost(void *ctx, JsRef info, JsRef error)
{
    Host *h = (Host *)ctx;
    (void)error;
    char *reason = js_get_text(info, "reason");
    bool wanted = reason && strcmp(reason, "destroyed") == 0;
    free(reason);
    if (h->running && !wanted) {
        char *message = js_get_text(info, "message");
        char text[HOST_TEXT_BYTES];
        shimmy_format_clip(text, sizeof text, "The graphics device was lost. %s", message ? message : "");
        free(message);
        host_fail(h, text);
    }
}

/** Ends the game when the WebGL2 context goes away. */
static void on_context_lost(void *ctx, JsRef event, JsRef error)
{
    Host *h = (Host *)ctx;
    (void)event;
    (void)error;
    if (h->running) {
        host_fail(h, "The graphics context was lost.");
    }
}

/** Watches the canvas and what it draws with. */
static void watch_canvas(Host *h, JsRef device)
{
    JsListen until = {false, js_get(h->ending, "signal")};
    js_listen(h->canvas, "contextmenu", until, (JsThen){on_context_menu, NULL});
    js_listen(h->canvas, "pointerdown", until, (JsThen){on_pointer_down, h});
    if (js_is_true(device)) {
        js_async(js_get(device, "lost"), "then", JS_NO_ARGS, (JsThen){on_device_lost, h});
    } else {
        js_listen(h->canvas, "webglcontextlost", until, (JsThen){on_context_lost, h});
    }
}

/** Tells the game its new size in device pixels. */
static void on_size(void *ctx, JsRef args, JsRef error)
{
    const Host *h = (const Host *)ctx;
    (void)error;
    JsRef box = js_get(js_item(js_item(args, 0), 0), "contentRect");
    double width = round(js_get_number(box, "width"));
    double height = round(js_get_number(box, "height"));
    if (h->running && width > 0 && height > 0) {
        js_call(h->module, "_shimmy_video_host_resized", JS_ARGS(js_number(width), js_number(height)));
    }
}

/** Follows the size of the canvas. SDL sizes it in device pixels but only listens to the window. */
static void watch_size(Host *h)
{
    h->observer = js_keep(js_new("ResizeObserver", JS_ARGS(js_function((JsThen){on_size, h}))));
    bool exact = js_has(js_get(js_get(js_global(), "ResizeObserverEntry"), "prototype"), "devicePixelContentBoxSize");
    JsRef options = js_object();
    js_set_text(options, "box", exact ? "device-pixel-content-box" : "content-box");
    js_call(h->observer, "observe", JS_ARGS(h->canvas, options));
}

/** Goes on once the game runs. */
static void on_game_started(void *ctx, JsRef value, JsRef error)
{
    Host *h = (Host *)ctx;
    (void)value;
    if (error) {
        host_start_failed(h, error);
        return;
    }
    host_set_status(h, "");
    if (!h->running) {
        host_start_done(h);
        return;
    }
    watch_size(h);
    if (!h->drop) {
        host_start_done(h);
    } else if (h->storage) {
        host_open_inbox(h);
    } else {
        refuse(h, "The browser gave the game no storage. A private window does that.");
    }
}

/** Learns where the game mounted its storage. */
static void on_mounted(void *ctx, JsRef args, JsRef error)
{
    Host *h = (Host *)ctx;
    (void)error;
    free(h->storage);
    h->storage = js_to_text(js_item(args, 0));
}

/** Downloads the saves when the game asks. */
static void on_export(void *ctx, JsRef args, JsRef error)
{
    (void)args;
    (void)error;
    host_export_saves((Host *)ctx, JS_UNDEFINED);
}

/** Passes a line of the game on. */
static void pass_line(Host *h, const char *method, JsRef args)
{
    char *line = js_to_text(js_item(args, 0));
    host_remember(h, line ? line : "");
    print(method, line ? line : "");
    free(line);
}

/** Takes a line of standard output. */
static void on_print(void *ctx, JsRef args, JsRef error)
{
    (void)error;
    pass_line((Host *)ctx, "log", args);
}

/** Takes a line of standard error. */
static void on_print_error(void *ctx, JsRef args, JsRef error)
{
    (void)error;
    pass_line((Host *)ctx, "warn", args);
}

/** Shows what the game is loading. */
static void on_status(void *ctx, JsRef args, JsRef error)
{
    (void)error;
    char *text = js_to_text(js_item(args, 0));
    host_set_status((Host *)ctx, text ? text : "");
    free(text);
}

/** Ends the game when its program aborts. */
static void on_abort(void *ctx, JsRef args, JsRef error)
{
    (void)error;
    char *reason = js_to_text(js_item(args, 0));
    char text[HOST_TEXT_BYTES];
    shimmy_format_clip(text, sizeof text, "The program aborted. %s", reason ? reason : "");
    free(reason);
    host_fail((Host *)ctx, text);
}

/** Ends the game when its program ends. */
static void on_exit_game(void *ctx, JsRef args, JsRef error)
{
    (void)args;
    (void)error;
    host_stop((Host *)ctx);
}

/** Tells SDL which element draws and which one hears the keys. */
static void on_pre_run(void *ctx, JsRef args, JsRef error)
{
    const Host *h = (const Host *)ctx;
    (void)args;
    (void)error;
    JsRef selector = js_call(js_text("#"), "concat", JS_ARGS(js_get(h->canvas, "id")));
    JsRef env = js_get(h->module, "ENV");
    js_set(env, "SDL_EMSCRIPTEN_CANVAS_SELECTOR", selector);
    js_set(env, "SDL_EMSCRIPTEN_KEYBOARD_ELEMENT", h->whole_page ? js_text("#window") : selector);
}

/** Adds what the game may call to its module object. */
static void add_hooks(Host *h, JsRef module)
{
    static const struct {
        const char *name;
        JsCallback run;
    } hooks[] = {{"shimmyPersistMounted", on_mounted}, {"shimmyExportSaves", on_export},
                 {"print", on_print},                  {"printErr", on_print_error},
                 {"setStatus", on_status},             {"onAbort", on_abort},
                 {"onExit", on_exit_game}};
    for (size_t i = 0; i < sizeof hooks / sizeof hooks[0]; ++i) {
        js_set(module, hooks[i].name, js_function((JsThen){hooks[i].run, h}));
    }
    js_set(module, "preRun", js_array(JS_ARGS(js_function((JsThen){on_pre_run, h}))));
}

/** Starts the program of the game. */
static void on_game_loaded(void *ctx, JsRef library, JsRef error)
{
    Host *h = (Host *)ctx;
    if (error) {
        host_start_failed(h, error);
        return;
    }
    h->running = true;
    js_async(library, "default", JS_ARGS(h->module), (JsThen){on_game_started, h});
}

/** Tells whether the browser has a feature, for the log. */
static const char *yes_or_no(bool has)
{
    return has ? "yes" : "no";
}

/** Takes the graphics that opened and loads the game. */
static void graphics_ready(Host *h, const char *api, JsRef device)
{
    js_set_text(js_module(), GRAPHICS, api);
    JsRef navigator = js_get(js_global(), "navigator");
    char line[HOST_TEXT_BYTES];
    shimmy_format_clip(line, sizeof line, "Page host: graphics %s, pointer lock %s, gamepad %s, touch %s", api,
                       yes_or_no(js_has(h->canvas, "requestPointerLock")), yes_or_no(js_has(navigator, "getGamepads")),
                       yes_or_no(js_get_number(navigator, "maxTouchPoints") > 0));
    host_note(h, line);
    watch_canvas(h, device);

    JsRef module = js_object();
    js_set(module, CANVAS, h->canvas);
    js_set_text(module, "shimmyGraphics", api);
    if (js_is_true(device)) {
        js_set(module, "preinitializedWebGPUDevice", device);
    }
    add_hooks(h, module);
    h->module = js_keep(module);
    js_import(h->address, (JsThen){on_game_loaded, h});
}

/** Notes why WebGPU is out and tries the next API. */
static void skip_webgpu(Host *h, const char *reason)
{
    host_note(h, reason);
    h->next_api += 1;
    next_graphics(h);
}

/** Notes the error that kept WebGPU from opening. */
static void webgpu_failed(Host *h, JsRef error)
{
    char cause[HOST_TEXT_BYTES];
    char text[HOST_TEXT_BYTES];
    host_message(error, cause, sizeof cause);
    shimmy_format_clip(text, sizeof text, "WebGPU did not open: %.4000s", cause);
    skip_webgpu(h, text);
}

/** Takes the WebGPU device. */
static void on_device(void *ctx, JsRef device, JsRef error)
{
    if (error) {
        webgpu_failed((Host *)ctx, error);
    } else {
        graphics_ready((Host *)ctx, WEBGPU, device);
    }
}

/** Asks the WebGPU adapter for a device, through the page when it wants to choose. */
static void on_adapter(void *ctx, JsRef adapter, JsRef error)
{
    Host *h = (Host *)ctx;
    static const char method[] = "requestDevice";
    if (error) {
        webgpu_failed(h, error);
    } else if (!js_is_true(adapter)) {
        skip_webgpu(h, "WebGPU has no adapter.");
    } else if (js_get_bool(h->options, method)) {
        js_async(h->options, method, JS_ARGS(adapter), (JsThen){on_device, h});
    } else {
        js_async(adapter, method, JS_NO_ARGS, (JsThen){on_device, h});
    }
}

/** Tells whether the browser really gives a WebGL2 context. */
static bool has_webgl2(void)
{
    JsRef canvas = js_new("OffscreenCanvas", JS_ARGS(js_number(1), js_number(1)));
    JsRef context = canvas ? js_call(canvas, "getContext", JS_ARGS(js_text(WEBGL2))) : JS_UNDEFINED;
    if (!js_is_true(context)) {
        return false;
    }
    JsRef loser = js_call(context, "getExtension", JS_ARGS(js_text("WEBGL_lose_context")));
    if (js_is_true(loser)) {
        js_call(loser, "loseContext", JS_NO_ARGS);
    }
    return true;
}

/** Answers the APIs the game can draw with, best first. */
static JsRef wanted_graphics(const Host *h)
{
    JsRef wanted = js_get(h->options, GRAPHICS);
    return js_is_true(wanted) ? wanted : js_array(JS_ARGS(js_text(WEBGPU), js_text(WEBGL2)));
}

/** Opens the first API of the list that this browser can really use. */
static void next_graphics(Host *h)
{
    JsRef wanted = wanted_graphics(h);
    int count = js_length(wanted);
    if (h->next_api >= count) {
        char *names = js_to_text(js_call(wanted, "join", JS_ARGS(js_text(" or "))));
        char text[HOST_TEXT_BYTES];
        shimmy_format_clip(text, sizeof text, "This browser has no graphics the game can use. It needs %s.",
                           names ? names : "");
        free(names);
        refuse(h, text);
        return;
    }
    if (js_same(js_item(wanted, h->next_api), js_text(WEBGPU))) {
        JsRef gpu = js_get(js_get(js_global(), "navigator"), "gpu");
        if (js_is_true(gpu)) {
            js_async(gpu, "requestAdapter", JS_NO_ARGS, (JsThen){on_adapter, h});
        } else {
            skip_webgpu(h, "WebGPU is not available.");
        }
        return;
    }
    if (has_webgl2()) {
        graphics_ready(h, WEBGL2, JS_UNDEFINED);
        return;
    }
    host_note(h, "WebGL2 is not available.");
    h->next_api += 1;
    next_graphics(h);
}

/** Reads what the browser says about the page. */
static HostPage read_page(void)
{
    JsRef window = js_get(js_global(), "window");
    return (HostPage){.secure = js_get_bool(js_global(), "isSecureContext"),
                      .isolated = js_get_bool(js_global(), "crossOriginIsolated"),
                      .framed = !js_same(window, js_get(window, "top"))};
}

/** Goes on with an isolated page and names what is missing on any other. */
static void judge_page(Host *h, const HostPage *page)
{
    char problems[HOST_TEXT_BYTES];
    if (!host_isolation_problems(page, problems, sizeof problems)) {
        next_graphics(h);
        return;
    }
    char text[HOST_TEXT_BYTES];
    shimmy_format_clip(text, sizeof text, "This page is not cross-origin isolated.\n%.4000s", problems);
    refuse(h, text);
}

/** Judges the headers that came with the page. */
static void on_headers(void *ctx, JsRef response, JsRef error)
{
    Host *h = (Host *)ctx;
    if (error) {
        host_start_failed(h, error);
        return;
    }
    JsRef headers = js_get(response, "headers");
    char *opener = js_to_text(js_call(headers, "get", JS_ARGS(js_text("Cross-Origin-Opener-Policy"))));
    char *embedder = js_to_text(js_call(headers, "get", JS_ARGS(js_text("Cross-Origin-Embedder-Policy"))));
    HostPage page = read_page();
    page.opener_policy = opener;
    page.embedder_policy = embedder;
    judge_page(h, &page);
    free(opener);
    free(embedder);
}

/** Checks the page before anything of the game loads. */
static void check_page(Host *h)
{
    HostPage page = read_page();
    if (page.isolated || !page.secure) {
        judge_page(h, &page);
        return;
    }
    JsRef request = js_object();
    js_set_text(request, "method", "HEAD");
    js_set_text(request, "cache", "no-store");
    JsRef address = js_get(js_get(js_global(), "location"), "href");
    js_async(js_global(), "fetch", JS_ARGS(address, request), (JsThen){on_headers, h});
}

/** Tells whether a page may set an option of this name. */
static bool is_option(const char *name)
{
    for (size_t i = 0; i < sizeof OPTIONS / sizeof OPTIONS[0]; ++i) {
        if (name && strcmp(name, OPTIONS[i]) == 0) {
            return true;
        }
    }
    return false;
}

/** Answers what is wrong with the names of the options, or NULL. */
static const char *judge_names(JsRef options)
{
    JsRef names = js_call(js_get(js_global(), "Object"), "keys", JS_ARGS(options));
    int count = js_length(names);
    for (int i = 0; i < count; ++i) {
        char *name = js_to_text(js_item(names, i));
        bool known = is_option(name);
        free(name);
        if (!known) {
            return "mountShimmy: options takes module, title, graphics, requestDevice, inbox and keyboard";
        }
    }
    return NULL;
}

/** Tells whether a value names a graphics API. */
static bool is_api(JsRef name)
{
    return js_same(name, js_text(WEBGPU)) || js_same(name, js_text(WEBGL2));
}

/** Answers what is wrong with the list of graphics APIs, or NULL. */
static const char *judge_graphics(const Host *h)
{
    JsRef wanted = wanted_graphics(h);
    int count = js_length(wanted);
    bool known = count > 0;
    for (int i = 0; i < count; ++i) {
        JsRef api = js_item(wanted, i);
        known = known && is_api(api);
    }
    return known ? NULL : "mountShimmy: graphics takes webgpu and webgl2";
}

/** Reads the inbox and keyboard options. Answers what is wrong with them, or NULL. */
static const char *read_input(Host *h)
{
    char *keyboard = js_get_text(h->options, "keyboard");
    h->whole_page = keyboard && strcmp(keyboard, "page") == 0;
    bool known = !keyboard || h->whole_page || strcmp(keyboard, CANVAS) == 0;
    free(keyboard);
    if (!known) {
        return "mountShimmy: keyboard is page or canvas";
    }
    JsRef inbox = js_get(h->options, "inbox");
    if (js_is_true(inbox)) {
        h->accept = js_get_text(inbox, "accept");
        h->chunk_bytes = js_get_number(inbox, "chunkBytes");
        bool typed = h->accept && h->accept[0];
        if (!typed || !(h->chunk_bytes > 0)) {
            return "mountShimmy: inbox needs accept and chunkBytes";
        }
    }
    return NULL;
}

/** Reads every option. Answers what is wrong with them, or NULL. */
static const char *read_options(Host *h)
{
    if (!js_get_bool(h->options, MODULE) || !js_is_true(h->container)) {
        return "mountShimmy: container and options.module are required";
    }
    const char *wrong = judge_names(h->options);
    wrong = wrong ? wrong : judge_graphics(h);
    wrong = wrong ? wrong : read_input(h);
    JsRef base = js_get(js_get(js_global(), "document"), "baseURI");
    JsRef address = js_new("URL", JS_ARGS(js_get(h->options, MODULE), base));
    h->address = js_get_text(address, "href");
    if (!wrong && !h->address) {
        return "mountShimmy: module is an address";
    }
    JsRef title = js_get(h->options, "title");
    h->title = js_to_text(js_is_true(title) ? title : js_text("Game"));
    return wrong;
}

/** Makes the function that is running answer a promise. Answers what settles it, kept. */
static JsRef promise_answer(void)
{
    JsRef answer = js_deferred();
    js_return(js_get(answer, "promise"));
    return js_keep(answer);
}

/** Answers a promise for files that a page adds. */
static void on_add_files(void *ctx, JsRef args, JsRef error)
{
    (void)error;
    host_add_files((Host *)ctx, js_item(args, 0), promise_answer());
}

/** Answers a promise for the download that a page asks for. */
static void on_export_saves(void *ctx, JsRef args, JsRef error)
{
    (void)args;
    (void)error;
    host_export_saves((Host *)ctx, promise_answer());
}

/** Mounts the host. The module object carries what the page passed and what it gets. */
static void mount(void *ctx, JsRef value, JsRef error)
{
    Host *h = (Host *)ctx;
    (void)value;
    (void)error;
    JsRef self = js_module();
    h->options = js_keep(js_get(self, "options"));
    h->container = js_keep(js_get(self, "container"));
    h->started = js_keep(js_deferred());
    h->ending = js_keep(js_new("AbortController", JS_NO_ARGS));
    js_set(self, "started", js_get(h->started, "promise"));

    const char *wrong = read_options(h);
    if (wrong) {
        js_call(h->started, "reject", JS_ARGS(js_new("TypeError", JS_ARGS(js_text(wrong)))));
        return;
    }
    host_build(h);
    js_set(self, CANVAS, h->canvas);
    js_set(self, "addFiles", js_function((JsThen){on_add_files, h}));
    js_set(self, "exportSaves", js_function((JsThen){on_export_saves, h}));

    JsListen until = {false, js_get(h->ending, "signal")};
    js_listen(js_global(), "error", until, (JsThen){on_page_error, h});
    js_listen(js_global(), "unhandledrejection", until, (JsThen){on_page_rejection, h});
    host_set_status(h, "Loading");
    check_page(h);
}

/** Mounts the host as soon as the page loads its module. */
int main(void)
{
    static Host host; /* The program lives as long as the page. */
    js_enter((JsThen){mount, &host});
    return 0;
}
