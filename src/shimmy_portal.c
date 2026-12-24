/* SPDX-License-Identifier: MIT */
#define _POSIX_C_SOURCE 200809L

#include "shimmy_portal.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

static int hex_value(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

bool shimmy_portal_uri_to_path(const char *uri, char *out_path, size_t out_cap)
{
    if (!uri || !out_path || out_cap == 0)
        return false;
    const char *p = NULL;
    if (strncmp(uri, "file:///", 8) == 0)
        p = uri + 7;
    else if (strncmp(uri, "file://localhost/", 17) == 0)
        p = uri + 16;
    else
        return false;

    size_t n = 0;
    while (*p) {
        char c = *p;
        if (c == '%') {
            int hi = hex_value(p[1]);
            int lo = (hi >= 0) ? hex_value(p[2]) : -1;
            if (hi < 0 || lo < 0)
                return false;
            c = (char)((hi << 4) | lo);
            if (c == '\0')
                return false;
            p += 3;
        } else {
            p += 1;
        }
        if (n + 1 >= out_cap)
            return false;
        out_path[n++] = c;
    }
    out_path[n] = '\0';
    return n > 0;
}

bool shimmy_portal_request_path(const char *unique_name, const char *token, char *out, size_t out_cap)
{
    if (!unique_name || !token || !out || out_cap == 0)
        return false;
    const char *prefix = "/org/freedesktop/portal/desktop/request/";
    size_t n = strlen(prefix);
    if (n + 1 >= out_cap)
        return false;
    memcpy(out, prefix, n);
    const char *s = (unique_name[0] == ':') ? unique_name + 1 : unique_name;
    for (; *s; ++s) {
        if (n + 1 >= out_cap)
            return false;
        out[n++] = (*s == '.') ? '_' : *s;
    }
    if (n + 1 >= out_cap)
        return false;
    out[n++] = '/';
    for (const char *t = token; *t; ++t) {
        if (n + 1 >= out_cap)
            return false;
        out[n++] = *t;
    }
    out[n] = '\0';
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

typedef struct {
    void *handle;
    char load_error[256];
#define SHIMMY_DBUS_MEMBER(name) __typeof__(&name) name;
    SHIMMY_DBUS_SYMBOLS(SHIMMY_DBUS_MEMBER)
#undef SHIMMY_DBUS_MEMBER
} DBusLib;

static DBusLib g_dbus;
static pthread_once_t g_dbus_once = PTHREAD_ONCE_INIT;
static pthread_mutex_t g_token_mu = PTHREAD_MUTEX_INITIALIZER;
static unsigned g_token_counter;

static void dbus_lib_load(void)
{
    void *h = dlopen("libdbus-1.so.3", RTLD_NOW | RTLD_LOCAL);
    if (!h) {
        const char *e = dlerror();
        snprintf(g_dbus.load_error, sizeof g_dbus.load_error, "portal: libdbus-1.so.3 failed to load: %s",
                 e ? e : "unknown");
        return;
    }
#define SHIMMY_DBUS_RESOLVE(name)                                                                    \
    {                                                                                                \
        void *sym = dlsym(h, #name);                                                                 \
        if (!sym) {                                                                                  \
            snprintf(g_dbus.load_error, sizeof g_dbus.load_error, "portal: libdbus-1 lacks %s", #name); \
            dlclose(h);                                                                              \
            return;                                                                                  \
        }                                                                                            \
        memcpy(&g_dbus.name, &sym, sizeof sym);                                                      \
    }
    SHIMMY_DBUS_SYMBOLS(SHIMMY_DBUS_RESOLVE)
#undef SHIMMY_DBUS_RESOLVE
    g_dbus.dbus_threads_init_default();
    g_dbus.handle = h;
}

static const char *k_portal_bus = "org.freedesktop.portal.Desktop";
static const char *k_portal_path = "/org/freedesktop/portal/desktop";
static const char *k_chooser_iface = "org.freedesktop.portal.FileChooser";

static bool append_entry_begin(DBusMessageIter *dict, DBusMessageIter *entry, DBusMessageIter *var,
                               const char *key, const char *sig)
{
    const DBusLib *L = &g_dbus;
    return L->dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, NULL, entry) &&
           L->dbus_message_iter_append_basic(entry, DBUS_TYPE_STRING, &key) &&
           L->dbus_message_iter_open_container(entry, DBUS_TYPE_VARIANT, sig, var);
}

static bool append_entry_end(DBusMessageIter *dict, DBusMessageIter *entry, DBusMessageIter *var)
{
    const DBusLib *L = &g_dbus;
    return L->dbus_message_iter_close_container(entry, var) &&
           L->dbus_message_iter_close_container(dict, entry);
}

static bool dict_add_string(DBusMessageIter *dict, const char *key, const char *value)
{
    DBusMessageIter entry, var;
    return append_entry_begin(dict, &entry, &var, key, "s") &&
           g_dbus.dbus_message_iter_append_basic(&var, DBUS_TYPE_STRING, &value) &&
           append_entry_end(dict, &entry, &var);
}

static bool dict_add_bool(DBusMessageIter *dict, const char *key, bool value)
{
    DBusMessageIter entry, var;
    dbus_bool_t b = value ? TRUE : FALSE;
    return append_entry_begin(dict, &entry, &var, key, "b") &&
           g_dbus.dbus_message_iter_append_basic(&var, DBUS_TYPE_BOOLEAN, &b) &&
           append_entry_end(dict, &entry, &var);
}

static bool dict_add_bytestring(DBusMessageIter *dict, const char *key, const char *value)
{
    const DBusLib *L = &g_dbus;
    DBusMessageIter entry, var, arr;
    const unsigned char *bytes = (const unsigned char *)value;
    int len = (int)strlen(value) + 1;
    return append_entry_begin(dict, &entry, &var, key, "ay") &&
           L->dbus_message_iter_open_container(&var, DBUS_TYPE_ARRAY, "y", &arr) &&
           L->dbus_message_iter_append_fixed_array(&arr, DBUS_TYPE_BYTE, &bytes, len) &&
           L->dbus_message_iter_close_container(&var, &arr) &&
           append_entry_end(dict, &entry, &var);
}

static bool dict_add_filters(DBusMessageIter *dict, const char *label, const char *filter)
{
    const DBusLib *L = &g_dbus;
    DBusMessageIter entry, var, filters, one, patterns, pat;
    if (!append_entry_begin(dict, &entry, &var, "filters", "a(sa(us))") ||
        !L->dbus_message_iter_open_container(&var, DBUS_TYPE_ARRAY, "(sa(us))", &filters) ||
        !L->dbus_message_iter_open_container(&filters, DBUS_TYPE_STRUCT, NULL, &one) ||
        !L->dbus_message_iter_append_basic(&one, DBUS_TYPE_STRING, &label) ||
        !L->dbus_message_iter_open_container(&one, DBUS_TYPE_ARRAY, "(us)", &patterns))
        return false;

    const char *p = filter;
    while (*p) {
        const char *end = strchr(p, ';');
        size_t len = end ? (size_t)(end - p) : strlen(p);
        if (len > 0 && len < 128) {
            char glob[128];
            memcpy(glob, p, len);
            glob[len] = '\0';
            const char *gp = glob;
            dbus_uint32_t kind = 0;
            if (!L->dbus_message_iter_open_container(&patterns, DBUS_TYPE_STRUCT, NULL, &pat) ||
                !L->dbus_message_iter_append_basic(&pat, DBUS_TYPE_UINT32, &kind) ||
                !L->dbus_message_iter_append_basic(&pat, DBUS_TYPE_STRING, &gp) ||
                !L->dbus_message_iter_close_container(&patterns, &pat))
                return false;
        }
        if (!end)
            break;
        p = end + 1;
    }

    return L->dbus_message_iter_close_container(&one, &patterns) &&
           L->dbus_message_iter_close_container(&filters, &one) &&
           L->dbus_message_iter_close_container(&var, &filters) &&
           append_entry_end(dict, &entry, &var);
}

static uint32_t portal_version(DBusConnection *conn, char *err, size_t err_cap)
{
    const DBusLib *L = &g_dbus;
    DBusMessage *msg = L->dbus_message_new_method_call(k_portal_bus, k_portal_path,
                                                       "org.freedesktop.DBus.Properties", "Get");
    if (!msg)
        return 0;
    DBusMessageIter it;
    L->dbus_message_iter_init_append(msg, &it);
    const char *prop = "version";
    if (!L->dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &k_chooser_iface) ||
        !L->dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &prop)) {
        L->dbus_message_unref(msg);
        return 0;
    }
    DBusError e;
    L->dbus_error_init(&e);
    DBusMessage *reply = L->dbus_connection_send_with_reply_and_block(conn, msg, DBUS_TIMEOUT_USE_DEFAULT, &e);
    L->dbus_message_unref(msg);
    if (!reply) {
        snprintf(err, err_cap, "portal: FileChooser is not served: %s", e.message ? e.message : "no reply");
        L->dbus_error_free(&e);
        return 0;
    }
    uint32_t version = 0;
    DBusMessageIter rit, var;
    if (L->dbus_message_iter_init(reply, &rit) && L->dbus_message_iter_get_arg_type(&rit) == DBUS_TYPE_VARIANT) {
        L->dbus_message_iter_recurse(&rit, &var);
        if (L->dbus_message_iter_get_arg_type(&var) == DBUS_TYPE_UINT32) {
            dbus_uint32_t v = 0;
            L->dbus_message_iter_get_basic(&var, &v);
            version = v;
        }
    }
    L->dbus_message_unref(reply);
    if (version == 0)
        snprintf(err, err_cap, "portal: FileChooser version is unreadable");
    return version;
}

static ShimmyPortalResult parse_response(DBusMessage *msg, char *out_path, size_t out_cap, char *err, size_t err_cap)
{
    const DBusLib *L = &g_dbus;
    DBusMessageIter it;
    if (!L->dbus_message_iter_init(msg, &it) || L->dbus_message_iter_get_arg_type(&it) != DBUS_TYPE_UINT32) {
        snprintf(err, err_cap, "portal: Response carries no code");
        return SHIMMY_PORTAL_UNAVAILABLE;
    }
    dbus_uint32_t code = 0;
    L->dbus_message_iter_get_basic(&it, &code);
    if (code == 1)
        return SHIMMY_PORTAL_CANCELLED;
    if (code != 0) {
        snprintf(err, err_cap, "portal: Response code %u", (unsigned)code);
        return SHIMMY_PORTAL_UNAVAILABLE;
    }
    if (!L->dbus_message_iter_next(&it) || L->dbus_message_iter_get_arg_type(&it) != DBUS_TYPE_ARRAY) {
        snprintf(err, err_cap, "portal: Response carries no results");
        return SHIMMY_PORTAL_UNAVAILABLE;
    }
    DBusMessageIter dict;
    L->dbus_message_iter_recurse(&it, &dict);
    while (L->dbus_message_iter_get_arg_type(&dict) == DBUS_TYPE_DICT_ENTRY) {
        DBusMessageIter entry, var, uris;
        L->dbus_message_iter_recurse(&dict, &entry);
        const char *key = NULL;
        if (L->dbus_message_iter_get_arg_type(&entry) == DBUS_TYPE_STRING)
            L->dbus_message_iter_get_basic(&entry, &key);
        if (key && strcmp(key, "uris") == 0 && L->dbus_message_iter_next(&entry) &&
            L->dbus_message_iter_get_arg_type(&entry) == DBUS_TYPE_VARIANT) {
            L->dbus_message_iter_recurse(&entry, &var);
            if (L->dbus_message_iter_get_arg_type(&var) == DBUS_TYPE_ARRAY) {
                L->dbus_message_iter_recurse(&var, &uris);
                if (L->dbus_message_iter_get_arg_type(&uris) == DBUS_TYPE_STRING) {
                    const char *uri = NULL;
                    L->dbus_message_iter_get_basic(&uris, &uri);
                    if (shimmy_portal_uri_to_path(uri, out_path, out_cap))
                        return SHIMMY_PORTAL_CHOSEN;
                    snprintf(err, err_cap, "portal: answer is not a local file: %s", uri ? uri : "");
                    return SHIMMY_PORTAL_UNAVAILABLE;
                }
            }
        }
        L->dbus_message_iter_next(&dict);
    }
    return SHIMMY_PORTAL_CANCELLED;
}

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

/* True when msg says that the portal left the bus. */
static bool portal_gone(DBusMessage *msg)
{
    const DBusLib *L = &g_dbus;
    if (!L->dbus_message_is_signal(msg, "org.freedesktop.DBus", "NameOwnerChanged"))
        return false;
    const char *text[3] = {NULL, NULL, NULL}; /* name, old owner, new owner */
    DBusMessageIter it;
    bool more = L->dbus_message_iter_init(msg, &it);
    for (int i = 0; i < 3 && more && L->dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_STRING; ++i) {
        L->dbus_message_iter_get_basic(&it, &text[i]);
        more = L->dbus_message_iter_next(&it);
    }
    return text[0] && text[2] && strcmp(text[0], k_portal_bus) == 0 && text[2][0] == '\0';
}

static bool add_response_match(DBusConnection *conn, const char *path)
{
    char rule[512];
    int n = snprintf(rule, sizeof rule,
                     "type='signal',interface='org.freedesktop.portal.Request',member='Response',path='%s'",
                     path);
    return n > 0 && (size_t)n < sizeof rule && add_match(conn, rule);
}

static DBusMessage *build_open_file(const ShimmyPortalRequest *req, const char *token)
{
    const DBusLib *L = &g_dbus;
    DBusMessage *msg = L->dbus_message_new_method_call(k_portal_bus, k_portal_path, k_chooser_iface, "OpenFile");
    if (!msg)
        return NULL;
    DBusMessageIter it, dict;
    L->dbus_message_iter_init_append(msg, &it);
    const char *parent = req->parent_window ? req->parent_window : "";
    const char *title = req->title ? req->title : "";
    bool ok = L->dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &parent) &&
              L->dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &title) &&
              L->dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "{sv}", &dict) &&
              dict_add_string(&dict, "handle_token", token) &&
              dict_add_bool(&dict, "modal", true) &&
              dict_add_string(&dict, "accept_label", "Select");
    if (ok && req->folder)
        ok = dict_add_bool(&dict, "directory", true);
    if (ok && req->current_folder && req->current_folder[0] == '/')
        ok = dict_add_bytestring(&dict, "current_folder", req->current_folder);
    if (ok && !req->folder && req->filter && req->filter[0])
        ok = dict_add_filters(&dict, (req->filter_label && req->filter_label[0]) ? req->filter_label : "Media",
                              req->filter);
    if (ok)
        ok = L->dbus_message_iter_close_container(&it, &dict);
    if (!ok) {
        L->dbus_message_unref(msg);
        return NULL;
    }
    return msg;
}

ShimmyPortalResult shimmy_portal_pick(const ShimmyPortalRequest *req,
                                      char *out_path,
                                      size_t out_cap,
                                      char *err,
                                      size_t err_cap)
{
    pthread_once(&g_dbus_once, dbus_lib_load);
    if (!g_dbus.handle) {
        snprintf(err, err_cap, "%s", g_dbus.load_error);
        return SHIMMY_PORTAL_UNAVAILABLE;
    }
    const DBusLib *L = &g_dbus;

    DBusError e;
    L->dbus_error_init(&e);
    DBusConnection *conn = L->dbus_bus_get_private(DBUS_BUS_SESSION, &e);
    if (!conn) {
        snprintf(err, err_cap, "portal: no session bus: %s", e.message ? e.message : "connect failed");
        L->dbus_error_free(&e);
        return SHIMMY_PORTAL_UNAVAILABLE;
    }
    L->dbus_connection_set_exit_on_disconnect(conn, FALSE);

    ShimmyPortalResult result = SHIMMY_PORTAL_UNAVAILABLE;
    DBusMessage *call = NULL;
    DBusMessage *reply = NULL;
    char expected[512];
    char returned[512];
    returned[0] = '\0';

    uint32_t version = portal_version(conn, err, err_cap);
    if (version == 0)
        goto done;
    if (req->folder && version < 3) {
        snprintf(err, err_cap, "portal: FileChooser version %u cannot choose folders", (unsigned)version);
        goto done;
    }

    char token[64];
    pthread_mutex_lock(&g_token_mu);
    unsigned counter = ++g_token_counter;
    pthread_mutex_unlock(&g_token_mu);
    snprintf(token, sizeof token, "shimmy%ld_%u", (long)getpid(), counter);

    const char *unique = L->dbus_bus_get_unique_name(conn);
    if (!unique || !shimmy_portal_request_path(unique, token, expected, sizeof expected) ||
        !add_response_match(conn, expected) ||
        !add_match(conn, "type='signal',sender='org.freedesktop.DBus',interface='org.freedesktop.DBus',"
                         "member='NameOwnerChanged',arg0='org.freedesktop.portal.Desktop'")) {
        snprintf(err, err_cap, "portal: cannot watch the request path");
        goto done;
    }

    call = build_open_file(req, token);
    if (!call) {
        snprintf(err, err_cap, "portal: cannot build the OpenFile call");
        goto done;
    }
    reply = L->dbus_connection_send_with_reply_and_block(conn, call, DBUS_TIMEOUT_USE_DEFAULT, &e);
    if (!reply) {
        snprintf(err, err_cap, "portal: OpenFile failed: %s", e.message ? e.message : "no reply");
        L->dbus_error_free(&e);
        goto done;
    }
    DBusMessageIter rit;
    if (L->dbus_message_iter_init(reply, &rit) && L->dbus_message_iter_get_arg_type(&rit) == DBUS_TYPE_OBJECT_PATH) {
        const char *handle = NULL;
        L->dbus_message_iter_get_basic(&rit, &handle);
        if (handle && strcmp(handle, expected) != 0) {
            int hn = snprintf(returned, sizeof returned, "%s", handle);
            if (hn < 0 || (size_t)hn >= sizeof returned || !add_response_match(conn, returned)) {
                snprintf(err, err_cap, "portal: cannot watch the returned request path");
                goto done;
            }
        }
    }

    for (;;) {
        DBusMessage *msg = L->dbus_connection_pop_message(conn);
        if (!msg) {
            if (!L->dbus_connection_read_write(conn, -1)) {
                snprintf(err, err_cap, "portal: session bus closed before the answer");
                break;
            }
            continue;
        }
        bool mine = false;
        if (L->dbus_message_is_signal(msg, "org.freedesktop.portal.Request", "Response")) {
            const char *path = L->dbus_message_get_path(msg);
            mine = path && (strcmp(path, expected) == 0 || (returned[0] && strcmp(path, returned) == 0));
        }
        if (mine)
            result = parse_response(msg, out_path, out_cap, err, err_cap);
        bool gone = !mine && portal_gone(msg);
        if (gone)
            snprintf(err, err_cap, "portal: the desktop portal stopped before the answer");
        L->dbus_message_unref(msg);
        if (mine || gone)
            break;
    }

done:
    if (reply)
        L->dbus_message_unref(reply);
    if (call)
        L->dbus_message_unref(call);
    L->dbus_connection_close(conn);
    L->dbus_connection_unref(conn);
    return result;
}

ShimmyPortalResult shimmy_portal_open(const char *parent_window,
                                      const char *uri_or_folder,
                                      bool folder,
                                      char *err,
                                      size_t err_cap)
{
    pthread_once(&g_dbus_once, dbus_lib_load);
    if (!g_dbus.handle) {
        snprintf(err, err_cap, "%s", g_dbus.load_error);
        return SHIMMY_PORTAL_UNAVAILABLE;
    }
    const DBusLib *L = &g_dbus;
    if (!uri_or_folder || !uri_or_folder[0]) {
        snprintf(err, err_cap, "portal: nothing to open");
        return SHIMMY_PORTAL_UNAVAILABLE;
    }
    int dir_fd = -1;
    if (folder) {
        dir_fd = open(uri_or_folder, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (dir_fd < 0) {
            snprintf(err, err_cap, "portal: cannot open folder %s", uri_or_folder);
            return SHIMMY_PORTAL_UNAVAILABLE;
        }
    }
    DBusError e;
    L->dbus_error_init(&e);
    DBusConnection *conn = L->dbus_bus_get_private(DBUS_BUS_SESSION, &e);
    if (!conn) {
        snprintf(err, err_cap, "portal: no session bus: %s", e.message ? e.message : "connect failed");
        L->dbus_error_free(&e);
        if (dir_fd >= 0)
            close(dir_fd);
        return SHIMMY_PORTAL_UNAVAILABLE;
    }
    L->dbus_connection_set_exit_on_disconnect(conn, FALSE);

    ShimmyPortalResult result = SHIMMY_PORTAL_UNAVAILABLE;
    DBusMessage *call = L->dbus_message_new_method_call(k_portal_bus, k_portal_path, "org.freedesktop.portal.OpenURI",
                                                        folder ? "OpenDirectory" : "OpenURI");
    if (call) {
        DBusMessageIter it, dict;
        const char *parent = parent_window ? parent_window : "";
        L->dbus_message_iter_init_append(call, &it);
        bool ok = L->dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &parent);
        if (folder)
            ok = ok && L->dbus_message_iter_append_basic(&it, DBUS_TYPE_UNIX_FD, &dir_fd);
        else
            ok = ok && L->dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &uri_or_folder);
        ok = ok && L->dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "{sv}", &dict) &&
             L->dbus_message_iter_close_container(&it, &dict);
        if (ok) {
            DBusMessage *reply = L->dbus_connection_send_with_reply_and_block(conn, call, DBUS_TIMEOUT_USE_DEFAULT, &e);
            if (reply) {
                result = SHIMMY_PORTAL_CHOSEN;
                L->dbus_message_unref(reply);
            } else {
                snprintf(err, err_cap, "portal: %s failed: %s", folder ? "OpenDirectory" : "OpenURI",
                         e.message ? e.message : "no reply");
                L->dbus_error_free(&e);
            }
        } else {
            snprintf(err, err_cap, "portal: cannot build the OpenURI call");
        }
        L->dbus_message_unref(call);
    }
    L->dbus_connection_close(conn);
    L->dbus_connection_unref(conn);
    if (dir_fd >= 0)
        close(dir_fd);
    return result;
}
