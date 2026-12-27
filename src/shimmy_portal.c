/* SPDX-License-Identifier: MIT */

#include "shimmy_portal.h"
#include "shimmy_format.h"

#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/** The layout of URIs, buffers and portal answers. */
enum {
    HEX_LETTER_BASE = 10,
    TRIPLE_SLASH_BYTES = 8,
    TRIPLE_SLASH_SKIP = 7,
    LOCALHOST_BYTES = 17,
    LOCALHOST_SKIP = 16,
    ESCAPE_BYTES = 3,
    LOAD_ERROR_BYTES = 256,
    MATCH_RULE_BYTES = 512,
    REQUEST_PATH_BYTES = 512,
    TOKEN_BYTES = 64,
    FOLDER_CHOOSER_VERSION = 3,
    OWNER_CHANGE_ARGS = 3
};

static const unsigned NIBBLE_BITS = 4u;

/** Answers the value of a hex digit, or -1. */
static int hex_value(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + HEX_LETTER_BASE;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + HEX_LETTER_BASE;
    }
    return -1;
}

/** Reads one character of a URI path and moves past it. False for a bad escape or an escaped NUL. */
static bool next_uri_char(const char **at, char *out)
{
    const char *p = *at;
    if (*p != '%') {
        *out = *p;
        *at = p + 1;
        return true;
    }
    int hi = hex_value(p[1]);
    int lo = (hi >= 0) ? hex_value(p[2]) : -1;
    if (hi < 0 || lo < 0) {
        return false;
    }
    *out = (char)(((unsigned)hi << NIBBLE_BITS) | (unsigned)lo);
    *at = p + ESCAPE_BYTES;
    return *out != '\0';
}

bool shimmy_portal_uri_to_path(const char *uri, char *out_path, size_t out_cap)
{
    if (!uri || !out_path || out_cap == 0) {
        return false;
    }
    const char *p = NULL;
    if (strncmp(uri, "file:///", TRIPLE_SLASH_BYTES) == 0) {
        p = uri + TRIPLE_SLASH_SKIP;
    } else if (strncmp(uri, "file://localhost/", LOCALHOST_BYTES) == 0) {
        p = uri + LOCALHOST_SKIP;
    } else {
        return false;
    }

    size_t n = 0;
    while (*p) {
        char c = '\0';
        if (!next_uri_char(&p, &c) || n + 1 >= out_cap) {
            return false;
        }
        out_path[n++] = c;
    }
    out_path[n] = '\0';
    return n > 0;
}

/** Text being written into a fixed buffer with room kept for the NUL. */
typedef struct {
    char *out;
    size_t cap;
    size_t n;
} PathText;

/** Appends one character. */
static bool put_char(PathText *t, char c)
{
    if (t->n + 1 >= t->cap) {
        return false;
    }
    t->out[t->n++] = c;
    return true;
}

bool shimmy_portal_request_path(const char *unique_name, const char *token, char *out, size_t out_cap)
{
    bool named = unique_name && token;
    bool room = out && out_cap != 0;
    if (!named || !room) {
        return false;
    }
    const char *prefix = "/org/freedesktop/portal/desktop/request/";
    size_t n = strlen(prefix);
    if (n + 1 >= out_cap) {
        return false;
    }
    memcpy(out, prefix, n);
    PathText path = {out, out_cap, n};
    const char *s = (unique_name[0] == ':') ? unique_name + 1 : unique_name;
    for (; *s; ++s) {
        if (!put_char(&path, (*s == '.') ? '_' : *s)) {
            return false;
        }
    }
    if (!put_char(&path, '/')) {
        return false;
    }
    for (const char *t = token; *t; ++t) {
        if (!put_char(&path, *t)) {
            return false;
        }
    }
    out[path.n] = '\0';
    return true;
}

#include <dbus/dbus.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <pthread.h>
#include <unistd.h>

#define SHIMMY_DBUS_SYMBOLS(X)                \
    X(dbus_threads_init_default)              \
    X(dbus_error_init)                        \
    X(dbus_error_free)                        \
    X(dbus_error_is_set)                      \
    X(dbus_bus_get_private)                   \
    X(dbus_bus_get_unique_name)               \
    X(dbus_bus_add_match)                     \
    X(dbus_connection_set_exit_on_disconnect) \
    X(dbus_connection_close)                  \
    X(dbus_connection_unref)                  \
    X(dbus_connection_send_with_reply_and_block) \
    X(dbus_connection_read_write)             \
    X(dbus_connection_pop_message)            \
    X(dbus_message_new_method_call)           \
    X(dbus_message_unref)                     \
    X(dbus_message_is_signal)                 \
    X(dbus_message_get_path)                  \
    X(dbus_message_iter_init)                 \
    X(dbus_message_iter_init_append)          \
    X(dbus_message_iter_append_basic)         \
    X(dbus_message_iter_append_fixed_array)   \
    X(dbus_message_iter_open_container)       \
    X(dbus_message_iter_close_container)      \
    X(dbus_message_iter_get_arg_type)         \
    X(dbus_message_iter_get_basic)            \
    X(dbus_message_iter_recurse)              \
    X(dbus_message_iter_next)

/** The loaded libdbus and why it did not load. */
typedef struct {
    void *handle;
    char load_error[LOAD_ERROR_BYTES];
/* NOLINTNEXTLINE(bugprone-macro-parentheses): a field name takes no parentheses. */
#define SHIMMY_DBUS_MEMBER(name) __typeof__(&name) name;
    SHIMMY_DBUS_SYMBOLS(SHIMMY_DBUS_MEMBER)
#undef SHIMMY_DBUS_MEMBER
} DBusLib;

static DBusLib g_dbus;
static pthread_once_t g_dbus_once = PTHREAD_ONCE_INIT;
static pthread_mutex_t g_token_mu = PTHREAD_MUTEX_INITIALIZER;
static unsigned g_token_counter;

/** Opens libdbus and finds every call, or records why it cannot. */
static void dbus_lib_load(void)
{
    void *h = dlopen("libdbus-1.so.3", RTLD_NOW | RTLD_LOCAL);
    if (!h) {
        const char *e = dlerror();
        shimmy_format_clip(g_dbus.load_error, sizeof g_dbus.load_error, "portal: libdbus-1.so.3 failed to load: %s",
                           e ? e : "unknown");
        return;
    }
#define SHIMMY_DBUS_RESOLVE(name)                                                                    \
    {                                                                                                \
        void *sym = dlsym(h, #name);                                                                 \
        if (!sym) {                                                                                  \
            shimmy_format_clip(g_dbus.load_error, sizeof g_dbus.load_error, "portal: libdbus-1 lacks %s", #name); \
            dlclose(h);                                                                              \
            return;                                                                                  \
        }                                                                                            \
        memcpy((void *)&g_dbus.name, (const void *)&sym, sizeof sym);                                                      \
    }
    SHIMMY_DBUS_SYMBOLS(SHIMMY_DBUS_RESOLVE)
#undef SHIMMY_DBUS_RESOLVE
    g_dbus.dbus_threads_init_default();
    g_dbus.handle = h;
}

static const char *k_portal_bus = "org.freedesktop.portal.Desktop";
static const char *k_portal_path = "/org/freedesktop/portal/desktop";
static const char *k_chooser_iface = "org.freedesktop.portal.FileChooser";
static const char k_no_reply[] = "no reply";

/** Opens one key and variant of an options dictionary. */
static bool append_entry_begin(DBusMessageIter *dict, DBusMessageIter *entry, DBusMessageIter *var,
                               const char *key, const char *sig)
{
    const DBusLib *L = &g_dbus;
    return L->dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, NULL, entry) &&
           L->dbus_message_iter_append_basic(entry, DBUS_TYPE_STRING, (const void *)&key) &&
           L->dbus_message_iter_open_container(entry, DBUS_TYPE_VARIANT, sig, var);
}

/** Closes what append_entry_begin opened. */
static bool append_entry_end(DBusMessageIter *dict, DBusMessageIter *entry, DBusMessageIter *var)
{
    const DBusLib *L = &g_dbus;
    return L->dbus_message_iter_close_container(entry, var) &&
           L->dbus_message_iter_close_container(dict, entry);
}

/** Adds a string option. */
static bool dict_add_string(DBusMessageIter *dict, const char *key, const char *value)
{
    DBusMessageIter entry, var;
    return append_entry_begin(dict, &entry, &var, key, "s") &&
           g_dbus.dbus_message_iter_append_basic(&var, DBUS_TYPE_STRING, (const void *)&value) &&
           append_entry_end(dict, &entry, &var);
}

/** Adds a yes or no option. */
static bool dict_add_bool(DBusMessageIter *dict, const char *key, bool value)
{
    DBusMessageIter entry, var;
    dbus_bool_t b = value ? TRUE : FALSE;
    return append_entry_begin(dict, &entry, &var, key, "b") &&
           g_dbus.dbus_message_iter_append_basic(&var, DBUS_TYPE_BOOLEAN, (const void *)&b) &&
           append_entry_end(dict, &entry, &var);
}

/** Adds a path option, which travels as bytes with their NUL. */
static bool dict_add_bytestring(DBusMessageIter *dict, const char *key, const char *value)
{
    const DBusLib *L = &g_dbus;
    DBusMessageIter entry, var, arr;
    const unsigned char *bytes = (const unsigned char *)value;
    int len = (int)strlen(value) + 1;
    if (!append_entry_begin(dict, &entry, &var, key, "ay")) {
        return false;
    }
    bool filled = L->dbus_message_iter_open_container(&var, DBUS_TYPE_ARRAY, "y", &arr) &&
                  L->dbus_message_iter_append_fixed_array(&arr, DBUS_TYPE_BYTE, (const void *)&bytes, len);
    return filled && L->dbus_message_iter_close_container(&var, &arr) && append_entry_end(dict, &entry, &var);
}

/** Reads the number inside the variant of a property answer, or 0. */
static uint32_t variant_u32(DBusMessage *reply)
{
    const DBusLib *L = &g_dbus;
    DBusMessageIter rit, var;
    if (!L->dbus_message_iter_init(reply, &rit) || L->dbus_message_iter_get_arg_type(&rit) != DBUS_TYPE_VARIANT) {
        return 0;
    }
    L->dbus_message_iter_recurse(&rit, &var);
    if (L->dbus_message_iter_get_arg_type(&var) != DBUS_TYPE_UINT32) {
        return 0;
    }
    dbus_uint32_t v = 0;
    L->dbus_message_iter_get_basic(&var, (void *)&v);
    return v;
}

/** Asks which version of the file chooser the portal serves, or 0 with the cause in err. */
static uint32_t portal_version(DBusConnection *conn, char *err, size_t err_cap)
{
    const DBusLib *L = &g_dbus;
    DBusMessage *msg = L->dbus_message_new_method_call(k_portal_bus, k_portal_path,
                                                       "org.freedesktop.DBus.Properties", "Get");
    if (!msg) {
        return 0;
    }
    DBusMessageIter it;
    L->dbus_message_iter_init_append(msg, &it);
    const char *prop = "version";
    if (!L->dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, (const void *)&k_chooser_iface) ||
        !L->dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, (const void *)&prop)) {
        L->dbus_message_unref(msg);
        return 0;
    }
    DBusError e;
    L->dbus_error_init(&e);
    DBusMessage *reply = L->dbus_connection_send_with_reply_and_block(conn, msg, DBUS_TIMEOUT_USE_DEFAULT, &e);
    L->dbus_message_unref(msg);
    if (!reply) {
        shimmy_format_clip(err, err_cap, "portal: FileChooser is not served: %s", e.message ? e.message : k_no_reply);
        L->dbus_error_free(&e);
        return 0;
    }
    uint32_t version = variant_u32(reply);
    L->dbus_message_unref(reply);
    if (version == 0) {
        shimmy_format_clip(err, err_cap, "portal: FileChooser version is unreadable");
    }
    return version;
}

/** Where the answer of a chooser goes. */
typedef struct {
    char *out_path;
    size_t out_cap;
    char *err;
    size_t err_cap;
} Answer;

/** Turns the first chosen URI into a path. */
static ShimmyPortalResult take_uri(DBusMessageIter *uris, const Answer *answer)
{
    const char *uri = NULL;
    g_dbus.dbus_message_iter_get_basic(uris, (void *)&uri);
    if (shimmy_portal_uri_to_path(uri, answer->out_path, answer->out_cap)) {
        return SHIMMY_PORTAL_CHOSEN;
    }
    shimmy_format_clip(answer->err, answer->err_cap, "portal: answer is not a local file: %s", uri ? uri : "");
    return SHIMMY_PORTAL_UNAVAILABLE;
}

/** Reads one entry of the results. True when it is a list of URIs, which leaves uris at the first. */
static bool find_uris(DBusMessageIter *dict, DBusMessageIter *uris)
{
    const DBusLib *L = &g_dbus;
    DBusMessageIter entry, var;
    L->dbus_message_iter_recurse(dict, &entry);
    const char *key = NULL;
    if (L->dbus_message_iter_get_arg_type(&entry) == DBUS_TYPE_STRING) {
        L->dbus_message_iter_get_basic(&entry, (void *)&key);
    }
    if (!key || strcmp(key, "uris") != 0 || !L->dbus_message_iter_next(&entry)) {
        return false;
    }
    if (L->dbus_message_iter_get_arg_type(&entry) != DBUS_TYPE_VARIANT) {
        return false;
    }
    L->dbus_message_iter_recurse(&entry, &var);
    if (L->dbus_message_iter_get_arg_type(&var) != DBUS_TYPE_ARRAY) {
        return false;
    }
    L->dbus_message_iter_recurse(&var, uris);
    return L->dbus_message_iter_get_arg_type(uris) == DBUS_TYPE_STRING;
}

/** Reads the Response signal of a chooser. */
static ShimmyPortalResult parse_response(DBusMessage *msg, const Answer *answer)
{
    const DBusLib *L = &g_dbus;
    DBusMessageIter it;
    if (!L->dbus_message_iter_init(msg, &it) || L->dbus_message_iter_get_arg_type(&it) != DBUS_TYPE_UINT32) {
        shimmy_format_clip(answer->err, answer->err_cap, "portal: Response carries no code");
        return SHIMMY_PORTAL_UNAVAILABLE;
    }
    dbus_uint32_t code = 0;
    L->dbus_message_iter_get_basic(&it, (void *)&code);
    if (code == 1) {
        return SHIMMY_PORTAL_CANCELLED;
    }
    if (code != 0) {
        shimmy_format_clip(answer->err, answer->err_cap, "portal: Response code %u", (unsigned)code);
        return SHIMMY_PORTAL_UNAVAILABLE;
    }
    if (!L->dbus_message_iter_next(&it) || L->dbus_message_iter_get_arg_type(&it) != DBUS_TYPE_ARRAY) {
        shimmy_format_clip(answer->err, answer->err_cap, "portal: Response carries no results");
        return SHIMMY_PORTAL_UNAVAILABLE;
    }
    DBusMessageIter dict;
    L->dbus_message_iter_recurse(&it, &dict);
    while (L->dbus_message_iter_get_arg_type(&dict) == DBUS_TYPE_DICT_ENTRY) {
        DBusMessageIter uris;
        if (find_uris(&dict, &uris)) {
            return take_uri(&uris, answer);
        }
        L->dbus_message_iter_next(&dict);
    }
    return SHIMMY_PORTAL_CANCELLED;
}

/** Subscribes to the signals a rule names. */
static bool add_match(DBusConnection *conn, const char *rule)
{
    const DBusLib *L = &g_dbus;
    DBusError e;
    L->dbus_error_init(&e);
    L->dbus_bus_add_match(conn, rule, &e);
    bool ok = !L->dbus_error_is_set(&e);
    L->dbus_error_free(&e);
    return ok;
}

/** True when msg says that the portal left the bus. */
static bool portal_gone(DBusMessage *msg)
{
    const DBusLib *L = &g_dbus;
    if (!L->dbus_message_is_signal(msg, "org.freedesktop.DBus", "NameOwnerChanged")) {
        return false;
    }
    const char *text[OWNER_CHANGE_ARGS] = {NULL, NULL, NULL}; /* name, old owner, new owner */
    DBusMessageIter it;
    bool more = L->dbus_message_iter_init(msg, &it);
    for (int i = 0; i < OWNER_CHANGE_ARGS && more; ++i) {
        if (L->dbus_message_iter_get_arg_type(&it) != DBUS_TYPE_STRING) {
            break;
        }
        L->dbus_message_iter_get_basic(&it, (void *)&text[i]);
        more = L->dbus_message_iter_next(&it);
    }
    bool owner = text[0] && text[2];
    return owner && strcmp(text[0], k_portal_bus) == 0 && text[2][0] == '\0';
}

/** Subscribes to the answer at a request path. */
static bool add_response_match(DBusConnection *conn, const char *path)
{
    char rule[MATCH_RULE_BYTES];
    int n = shimmy_format_len(rule, sizeof rule,
                     "type='signal',interface='org.freedesktop.portal.Request',member='Response',path='%s'",
                     path);
    return n > 0 && (size_t)n < sizeof rule && add_match(conn, rule);
}

/** Writes the arguments of OpenFile: the parent window, the title and the options. */
static bool fill_open_file(DBusMessage *msg, const ShimmyPortalRequest *req, const char *token)
{
    const DBusLib *L = &g_dbus;
    DBusMessageIter it, dict;
    L->dbus_message_iter_init_append(msg, &it);
    const char *parent = req->parent_window ? req->parent_window : "";
    const char *title = req->title ? req->title : "";
    bool ok = L->dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, (const void *)&parent) &&
              L->dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, (const void *)&title) &&
              L->dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "{sv}", &dict);
    ok = ok && dict_add_string(&dict, "handle_token", token) && dict_add_bool(&dict, "modal", true);
    ok = ok && dict_add_string(&dict, "accept_label", "Select") && dict_add_bool(&dict, "directory", true);
    if (ok && req->current_folder && req->current_folder[0] == '/') {
        ok = dict_add_bytestring(&dict, "current_folder", req->current_folder);
    }
    if (ok) {
        ok = L->dbus_message_iter_close_container(&it, &dict);
    }
    return ok;
}

/** Builds the call that shows the folder chooser, or answers null. */
static DBusMessage *build_open_file(const ShimmyPortalRequest *req, const char *token)
{
    const DBusLib *L = &g_dbus;
    DBusMessage *msg = L->dbus_message_new_method_call(k_portal_bus, k_portal_path, k_chooser_iface, "OpenFile");
    if (!msg) {
        return NULL;
    }
    if (!fill_open_file(msg, req, token)) {
        L->dbus_message_unref(msg);
        return NULL;
    }
    return msg;
}

/** One chooser conversation: the connection, its error slot and the paths it listens on. */
typedef struct {
    DBusConnection *conn;
    DBusError *error;
    char token[TOKEN_BYTES];
    char expected[REQUEST_PATH_BYTES];
    char returned[REQUEST_PATH_BYTES];
} Chooser;

/** Tells whether the portal can choose folders. */
static bool chooser_usable(DBusConnection *conn, char *err, size_t err_cap)
{
    uint32_t version = portal_version(conn, err, err_cap);
    if (version == 0) {
        return false;
    }
    if (version < FOLDER_CHOOSER_VERSION) {
        shimmy_format_clip(err, err_cap, "portal: FileChooser version %u cannot choose folders", (unsigned)version);
        return false;
    }
    return true;
}

/** Names this request and listens for its answer and for the portal leaving, before the call. */
static bool watch_request(Chooser *c)
{
    pthread_mutex_lock(&g_token_mu);
    unsigned counter = ++g_token_counter;
    pthread_mutex_unlock(&g_token_mu);
    shimmy_format_clip(c->token, sizeof c->token, "shimmy%" PRIdMAX "_%u", (intmax_t)getpid(), counter);

    const char *unique = g_dbus.dbus_bus_get_unique_name(c->conn);
    if (!unique || !shimmy_portal_request_path(unique, c->token, c->expected, sizeof c->expected)) {
        return false;
    }
    return add_response_match(c->conn, c->expected) &&
           add_match(c->conn, "type='signal',sender='org.freedesktop.DBus',interface='org.freedesktop.DBus',"
                              "member='NameOwnerChanged',arg0='org.freedesktop.portal.Desktop'");
}

/** Listens on the path the portal answered with when it is not the expected one. */
static bool watch_returned(Chooser *c, DBusMessage *reply)
{
    const DBusLib *L = &g_dbus;
    DBusMessageIter rit;
    if (!L->dbus_message_iter_init(reply, &rit) || L->dbus_message_iter_get_arg_type(&rit) != DBUS_TYPE_OBJECT_PATH) {
        return true;
    }
    const char *handle = NULL;
    L->dbus_message_iter_get_basic(&rit, (void *)&handle);
    if (!handle || strcmp(handle, c->expected) == 0) {
        return true;
    }
    int hn = snprintf(c->returned, sizeof c->returned, "%s", handle);
    return hn >= 0 && (size_t)hn < sizeof c->returned && add_response_match(c->conn, c->returned);
}

/** Tells whether msg is the answer to this request. */
static bool is_answer(const Chooser *c, DBusMessage *msg)
{
    const DBusLib *L = &g_dbus;
    if (!L->dbus_message_is_signal(msg, "org.freedesktop.portal.Request", "Response")) {
        return false;
    }
    const char *path = L->dbus_message_get_path(msg);
    if (!path) {
        return false;
    }
    if (strcmp(path, c->expected) == 0) {
        return true;
    }
    return c->returned[0] && strcmp(path, c->returned) == 0;
}

/** Waits for the answer, with no time limit, until it comes or the portal or the bus goes. */
static ShimmyPortalResult await_response(const Chooser *c, const Answer *answer)
{
    const DBusLib *L = &g_dbus;
    for (;;) {
        DBusMessage *msg = L->dbus_connection_pop_message(c->conn);
        if (!msg) {
            if (!L->dbus_connection_read_write(c->conn, -1)) {
                shimmy_format_clip(answer->err, answer->err_cap, "portal: session bus closed before the answer");
                return SHIMMY_PORTAL_UNAVAILABLE;
            }
            continue;
        }
        bool mine = is_answer(c, msg);
        ShimmyPortalResult result = SHIMMY_PORTAL_UNAVAILABLE;
        if (mine) {
            result = parse_response(msg, answer);
        }
        bool gone = !mine && portal_gone(msg);
        if (gone) {
            shimmy_format_clip(answer->err, answer->err_cap, "portal: the desktop portal stopped before the answer");
        }
        L->dbus_message_unref(msg);
        if (mine || gone) {
            return result;
        }
    }
}

/** Sends OpenFile and waits for the choice. */
static ShimmyPortalResult send_and_wait(Chooser *c, DBusMessage *call, const Answer *answer)
{
    const DBusLib *L = &g_dbus;
    DBusMessage *reply = L->dbus_connection_send_with_reply_and_block(c->conn, call, DBUS_TIMEOUT_USE_DEFAULT, c->error);
    if (!reply) {
        shimmy_format_clip(answer->err, answer->err_cap, "portal: OpenFile failed: %s",
                           c->error->message ? c->error->message : k_no_reply);
        L->dbus_error_free(c->error);
        return SHIMMY_PORTAL_UNAVAILABLE;
    }
    ShimmyPortalResult result = SHIMMY_PORTAL_UNAVAILABLE;
    if (watch_returned(c, reply)) {
        result = await_response(c, answer);
    } else {
        shimmy_format_clip(answer->err, answer->err_cap, "portal: cannot watch the returned request path");
    }
    L->dbus_message_unref(reply);
    return result;
}

/** Runs the chooser on an open connection. */
static ShimmyPortalResult converse(Chooser *c, const ShimmyPortalRequest *req, const Answer *answer)
{
    if (!chooser_usable(c->conn, answer->err, answer->err_cap)) {
        return SHIMMY_PORTAL_UNAVAILABLE;
    }
    if (!watch_request(c)) {
        shimmy_format_clip(answer->err, answer->err_cap, "portal: cannot watch the request path");
        return SHIMMY_PORTAL_UNAVAILABLE;
    }
    DBusMessage *call = build_open_file(req, c->token);
    if (!call) {
        shimmy_format_clip(answer->err, answer->err_cap, "portal: cannot build the OpenFile call");
        return SHIMMY_PORTAL_UNAVAILABLE;
    }
    ShimmyPortalResult result = send_and_wait(c, call, answer);
    g_dbus.dbus_message_unref(call);
    return result;
}

/** Loads libdbus once. False with the cause in err. */
static bool dbus_ready(char *err, size_t err_cap)
{
    pthread_once(&g_dbus_once, dbus_lib_load);
    if (!g_dbus.handle) {
        shimmy_format_clip(err, err_cap, "%s", g_dbus.load_error);
        return false;
    }
    return true;
}

/** Opens a connection of its own to the session bus, or answers null with the cause in err. */
static DBusConnection *connect_session(DBusError *e, char *err, size_t err_cap)
{
    const DBusLib *L = &g_dbus;
    L->dbus_error_init(e);
    DBusConnection *conn = L->dbus_bus_get_private(DBUS_BUS_SESSION, e);
    if (!conn) {
        shimmy_format_clip(err, err_cap, "portal: no session bus: %s", e->message ? e->message : "connect failed");
        L->dbus_error_free(e);
        return NULL;
    }
    L->dbus_connection_set_exit_on_disconnect(conn, FALSE);
    return conn;
}

/** Closes and releases a connection. */
static void disconnect(DBusConnection *conn)
{
    g_dbus.dbus_connection_close(conn);
    g_dbus.dbus_connection_unref(conn);
}

ShimmyPortalResult shimmy_portal_pick(const ShimmyPortalRequest *req,
                                      char *out_path,
                                      size_t out_cap,
                                      char *err,
                                      size_t err_cap)
{
    if (!dbus_ready(err, err_cap)) {
        return SHIMMY_PORTAL_UNAVAILABLE;
    }
    DBusError e;
    Chooser chooser;
    chooser.conn = connect_session(&e, err, err_cap);
    if (!chooser.conn) {
        return SHIMMY_PORTAL_UNAVAILABLE;
    }
    chooser.error = &e;
    chooser.returned[0] = '\0';
    Answer answer = {out_path, out_cap, err, err_cap};
    ShimmyPortalResult result = converse(&chooser, req, &answer);
    disconnect(chooser.conn);
    return result;
}

/** What an OpenURI call opens. */
typedef struct {
    const char *parent_window;
    const char *uri_or_folder;
    bool folder;
    int dir_fd; /* The open folder, or -1 for a link. */
} OpenRequest;

/** Writes the arguments of OpenURI or OpenDirectory. */
static bool fill_open_call(DBusMessage *call, const OpenRequest *open_req)
{
    const DBusLib *L = &g_dbus;
    DBusMessageIter it, dict;
    const char *parent = open_req->parent_window ? open_req->parent_window : "";
    const char *uri = open_req->uri_or_folder;
    L->dbus_message_iter_init_append(call, &it);
    bool ok = L->dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, (const void *)&parent);
    if (open_req->folder) {
        ok = ok && L->dbus_message_iter_append_basic(&it, DBUS_TYPE_UNIX_FD, (const void *)&open_req->dir_fd);
    } else {
        ok = ok && L->dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, (const void *)&uri);
    }
    return ok && L->dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "{sv}", &dict) &&
           L->dbus_message_iter_close_container(&it, &dict);
}

/** Asks the portal to open the request. */
static ShimmyPortalResult send_open(DBusConnection *conn, const OpenRequest *open_req, DBusError *e, const Answer *answer)
{
    const DBusLib *L = &g_dbus;
    const char *method = open_req->folder ? "OpenDirectory" : "OpenURI";
    DBusMessage *call = L->dbus_message_new_method_call(k_portal_bus, k_portal_path, "org.freedesktop.portal.OpenURI",
                                                        method);
    if (!call) {
        return SHIMMY_PORTAL_UNAVAILABLE;
    }
    ShimmyPortalResult result = SHIMMY_PORTAL_UNAVAILABLE;
    if (fill_open_call(call, open_req)) {
        DBusMessage *reply = L->dbus_connection_send_with_reply_and_block(conn, call, DBUS_TIMEOUT_USE_DEFAULT, e);
        if (reply) {
            result = SHIMMY_PORTAL_CHOSEN;
            L->dbus_message_unref(reply);
        } else {
            shimmy_format_clip(answer->err, answer->err_cap, "portal: %s failed: %s", method,
                               e->message ? e->message : k_no_reply);
            L->dbus_error_free(e);
        }
    } else {
        shimmy_format_clip(answer->err, answer->err_cap, "portal: cannot build the OpenURI call");
    }
    L->dbus_message_unref(call);
    return result;
}

/** Connects and opens the request. */
static ShimmyPortalResult open_on_bus(const OpenRequest *open_req, char *err, size_t err_cap)
{
    DBusError e;
    DBusConnection *conn = connect_session(&e, err, err_cap);
    if (!conn) {
        return SHIMMY_PORTAL_UNAVAILABLE;
    }
    Answer answer = {NULL, 0, err, err_cap};
    ShimmyPortalResult result = send_open(conn, open_req, &e, &answer);
    disconnect(conn);
    return result;
}

ShimmyPortalResult shimmy_portal_open(const char *parent_window,
                                      const char *uri_or_folder,
                                      bool folder,
                                      char *err,
                                      size_t err_cap)
{
    if (!dbus_ready(err, err_cap)) {
        return SHIMMY_PORTAL_UNAVAILABLE;
    }
    if (!uri_or_folder || !uri_or_folder[0]) {
        shimmy_format_clip(err, err_cap, "portal: nothing to open");
        return SHIMMY_PORTAL_UNAVAILABLE;
    }
    OpenRequest open_req = {parent_window, uri_or_folder, folder, -1};
    if (folder) {
        open_req.dir_fd = open(uri_or_folder, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (open_req.dir_fd < 0) {
            shimmy_format_clip(err, err_cap, "portal: cannot open folder %s", uri_or_folder);
            return SHIMMY_PORTAL_UNAVAILABLE;
        }
    }
    ShimmyPortalResult result = open_on_bus(&open_req, err, err_cap);
    if (open_req.dir_fd >= 0) {
        close(open_req.dir_fd);
    }
    return result;
}
