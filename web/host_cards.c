/* SPDX-License-Identifier: MIT */
/* What the page host shows: the canvas, the status line and the crash card. */
#include "host.h"

#include "shimmy_format.h"

#include <stdlib.h>

/** The style sheet of the host. */
static const char STYLE[] = {
#embed "host.css"
    , '\0'};

/** Longest id of a canvas. */
enum { ID_BYTES = 48 };

JsRef host_element(const char *tag, const char *class_name)
{
    JsRef made = js_call(js_get(js_global(), "document"), "createElement", JS_ARGS(js_text(tag)));
    js_set_text(made, "className", class_name);
    return made;
}

/** The property that holds the text of an element. */
static const char TEXT[] = "textContent";

void host_write(JsRef element, const char *text)
{
    js_set_text(element, TEXT, text);
}

/** Makes an element that holds a text. */
static JsRef text_element(const char *tag, const char *class_name, const char *text)
{
    JsRef made = host_element(tag, class_name);
    host_write(made, text);
    return made;
}

void host_append(JsRef parent, JsArgs children)
{
    js_call(parent, "append", children);
}

void host_show(JsRef element, bool shown)
{
    js_set_bool(element, "hidden", !shown);
}

JsRef host_button(const char *text, JsThen pressed)
{
    JsRef button = text_element("button", "", text);
    js_set_text(button, "type", "button");
    js_listen(button, "click", (JsListen){false, JS_UNDEFINED}, pressed);
    return button;
}

/** Keeps a key on the card. SDL listens on the page and would swallow it. */
static void on_card_key(void *ctx, JsRef event, JsRef error)
{
    (void)ctx;
    (void)error;
    js_call(event, "stopPropagation", JS_NO_ARGS);
}

JsRef host_card(const char *class_name, const char *heading)
{
    char classes[ID_BYTES];
    shimmy_format_clip(classes, sizeof classes, "shimmy-card %s", class_name);
    JsRef card = host_element("section", classes);
    host_show(card, false);
    if (heading[0]) {
        host_append(card, JS_ARGS(text_element("h1", "", heading)));
    }
    static const char *const keys[] = {"keydown", "keypress", "keyup"};
    for (size_t i = 0; i < sizeof keys / sizeof keys[0]; ++i) {
        js_listen(card, keys[i], (JsListen){false, JS_UNDEFINED}, (JsThen){on_card_key, NULL});
    }
    return card;
}

/** Loads the page again. */
static void on_reload(void *ctx, JsRef event, JsRef error)
{
    (void)ctx;
    (void)event;
    (void)error;
    js_call(js_get(js_global(), "location"), "reload", JS_NO_ARGS);
}

/** Downloads the saves from the crash card. */
static void on_save(void *ctx, JsRef event, JsRef error)
{
    (void)event;
    (void)error;
    host_export_saves((Host *)ctx, JS_UNDEFINED);
}

/** Says on the button how the copy went. */
static void on_copied(void *ctx, JsRef value, JsRef error)
{
    const Host *h = (const Host *)ctx;
    (void)value;
    char text[HOST_TEXT_BYTES] = "Copied";
    if (error) {
        host_message(error, text, sizeof text);
    }
    host_write(h->crash_copy, text);
}

/** Copies the crash card and the name of the browser. */
static void on_copy(void *ctx, JsRef event, JsRef error)
{
    Host *h = (Host *)ctx;
    (void)event;
    (void)error;
    JsRef navigator = js_get(js_global(), "navigator");
    JsRef parts = js_array(JS_ARGS(js_get(h->crash_message, TEXT), js_get(h->crash_log, TEXT),
                                   js_get(navigator, "userAgent")));
    JsRef details = js_call(parts, "join", JS_ARGS(js_text("\n\n")));
    js_async(js_get(navigator, "clipboard"), "writeText", JS_ARGS(details), (JsThen){on_copied, h});
}

/** Builds the card that says why the game stopped. */
static void build_crash(Host *h)
{
    static const char heading[] = "The game stopped";
    h->crash = js_keep(host_card("shimmy-crash", heading));
    h->crash_message = js_keep(host_element("p", "shimmy-message"));
    h->crash_log = js_keep(host_element("pre", ""));
    h->crash_copy = js_keep(host_button("Copy details", (JsThen){on_copy, h}));
    h->crash_save = js_keep(host_button("Download saves", (JsThen){on_save, h}));
    h->crash_reload = js_keep(host_button("Reload", (JsThen){on_reload, h}));
    host_append(h->crash, JS_ARGS(h->crash_message, h->crash_log, h->crash_copy, h->crash_save, h->crash_reload));
    js_set_text(h->crash, "role", "alertdialog");
    js_set_text(h->crash, "ariaLabel", heading);
}

/** Gives the page the style sheet once, however many hosts it has. */
static void add_style(JsRef document)
{
    static const char mark[] = "shimmyHostStyle";
    if (js_get_bool(js_global(), mark)) {
        return;
    }
    JsRef sheet = js_new("CSSStyleSheet", JS_NO_ARGS);
    js_call(sheet, "replaceSync", JS_ARGS(js_text(STYLE)));
    js_call(js_get(document, "adoptedStyleSheets"), "push", JS_ARGS(sheet));
    js_set(js_global(), mark, sheet);
}

/** Builds the canvas under an id that no other host of the page has. */
static void build_canvas(Host *h, JsRef document)
{
    JsRef others = js_call(document, "getElementsByClassName", JS_ARGS(js_text("shimmy-canvas")));
    char id[ID_BYTES];
    shimmy_format_clip(id, sizeof id, "shimmy-canvas-%d", js_length(others) + 1);
    h->canvas = js_keep(host_element("canvas", "shimmy-canvas"));
    js_set_text(h->canvas, "id", id);
    js_set(h->canvas, "tabIndex", js_number(h->whole_page ? -1 : 0));
    js_set_text(h->canvas, "ariaLabel", h->title);
}

void host_build(Host *h)
{
    JsRef document = js_get(js_global(), "document");
    build_canvas(h, document);

    h->status = js_keep(host_card("shimmy-status", ""));
    h->status_text = js_keep(host_element("p", ""));
    js_set_text(h->status, "role", "status");
    host_append(h->status, JS_ARGS(h->status_text));
    build_crash(h);

    h->root = js_keep(host_element("div", "shimmy-host"));
    host_append(h->root, JS_ARGS(h->canvas, h->status, h->crash));
    if (h->accept) {
        h->drop = js_keep(host_build_drop(h));
        host_append(h->root, JS_ARGS(h->drop));
    }
    add_style(document);
    host_append(h->container, JS_ARGS(h->root));
}

void host_set_status(Host *h, const char *text)
{
    if (h->crashed) {
        return;
    }
    host_write(h->status_text, text);
    host_show(h->status, text[0] != '\0');
}

void host_show_crash(Host *h, const char *message)
{
    host_show(h->status, false);
    if (h->drop) {
        host_show(h->drop, false);
    }
    char *lines = host_log_text(&h->log);
    host_write(h->crash_message, message);
    host_write(h->crash_log, lines ? lines : "");
    free(lines);
    host_show(h->crash_save, h->storage != NULL);
    host_show(h->crash, true);
    js_call(h->crash_reload, "focus", JS_NO_ARGS);
}
