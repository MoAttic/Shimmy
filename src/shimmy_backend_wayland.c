/* SPDX-License-Identifier: MIT */
/* Native Wayland backend: xdg-shell toplevel, wl_shm software buffers, wl_seat pointer and
 * keyboard through xkbcommon, wayland-cursor arrow, xdg-decoration and xdg-foreign when served. */

#include "shimmy/linux_backend.h"
#include "shimmy_linux_internal.h"

#include "xdg-decoration-unstable-v1-client-protocol.h"
#include "xdg-foreign-unstable-v2-client-protocol.h"
#include "xdg-shell-client-protocol.h"
#include "shimmy_format.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/mman.h>
#include <sys/timerfd.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include <wayland-cursor.h>
#include <xkbcommon/xkbcommon.h>

#define WL_BUFFER_COUNT 2
#define WL_CURSOR_SIZE 24
#define WL_SCROLL_STEP 10.0
#define WL_CLIP_TIMEOUT_MS 2000

typedef struct {
    struct wl_buffer *buffer;
    uint8_t *pixels;
    bool busy;
} ShmBuffer;

struct ShimmyLinuxWindow {
    ShimmyLinuxEventFn on_event;
    void *userdata;
    int width;
    int height;

    struct wl_display *display;
    struct wl_registry *registry;
    struct wl_compositor *compositor;
    uint32_t compositor_version;
    struct wl_shm *shm;
    struct xdg_wm_base *wm_base;
    struct wl_seat *seat;
    struct wl_pointer *pointer;
    struct wl_keyboard *keyboard;
    struct zxdg_decoration_manager_v1 *deco_manager;
    struct zxdg_toplevel_decoration_v1 *deco;
    struct zxdg_exporter_v2 *exporter;
    struct zxdg_exported_v2 *exported;
    char export_handle[200];

    struct wl_surface *surface;
    struct xdg_surface *xdg_surface;
    struct xdg_toplevel *toplevel;
    bool configured;

    int shm_fd;
    uint8_t *shm_data;
    size_t shm_size;
    struct wl_shm_pool *pool;
    ShmBuffer buffers[WL_BUFFER_COUNT];
    const uint8_t *pending_rgba;

    struct wl_cursor_theme *cursor_theme;
    struct wl_cursor_image *cursor_image;
    struct wl_cursor_image *hand_image; /* The pointing hand over a clickable badge. */
    struct wl_surface *cursor_surface;
    bool hand;
    bool pointer_inside;
    uint32_t enter_serial;
    int pointer_x;
    int pointer_y;
    uint32_t press_serial;
    uint32_t input_serial;
    double scroll_acc;

    struct xkb_context *xkb;
    struct xkb_keymap *keymap;
    struct xkb_state *xkb_state;
    int32_t repeat_rate;
    int32_t repeat_delay;
    uint32_t repeat_key;
    int timer_fd;
    int epoll_fd;

    struct wl_data_device_manager *ddm;
    uint32_t ddm_version;
    struct wl_data_device *data_device;
    struct wl_data_source *clip_source;
    char *clip_text;
    size_t clip_len;
};

static void emit(ShimmyLinuxWindow *w, ShimmyLinuxEvent *ev)
{
    if (w->on_event) {
        w->on_event(w->userdata, ev);
    }
}

static void emit_simple(ShimmyLinuxWindow *w, ShimmyLinuxEventType type)
{
    ShimmyLinuxEvent ev;
    memset(&ev, 0, sizeof ev);
    ev.type = type;
    emit(w, &ev);
}

/* ---- buffers ---- */

static void rgba_to_xrgb(const uint8_t *rgba, uint8_t *dst, int w, int h)
{
    size_t count = (size_t)w * (size_t)h;
    for (size_t i = 0; i < count; ++i) {
        dst[i * 4 + 0] = rgba[i * 4 + 2];
        dst[i * 4 + 1] = rgba[i * 4 + 1];
        dst[i * 4 + 2] = rgba[i * 4 + 0];
        dst[i * 4 + 3] = 0xFF;
    }
}

static void commit_frame(ShimmyLinuxWindow *w, const uint8_t *rgba)
{
    ShmBuffer *free_buf = NULL;
    for (int i = 0; i < WL_BUFFER_COUNT; ++i) {
        if (!w->buffers[i].busy) {
            free_buf = &w->buffers[i];
            break;
        }
    }
    if (!free_buf) {
        w->pending_rgba = rgba;
        return;
    }
    w->pending_rgba = NULL;
    rgba_to_xrgb(rgba, free_buf->pixels, w->width, w->height);
    wl_surface_attach(w->surface, free_buf->buffer, 0, 0);
    if (w->compositor_version >= 4) {
        wl_surface_damage_buffer(w->surface, 0, 0, w->width, w->height);
    } else {
        wl_surface_damage(w->surface, 0, 0, w->width, w->height);
    }
    wl_surface_commit(w->surface);
    free_buf->busy = true;
}

static void buffer_release(void *data, struct wl_buffer *buffer)
{
    ShimmyLinuxWindow *w = (ShimmyLinuxWindow *)data;
    for (int i = 0; i < WL_BUFFER_COUNT; ++i) {
        if (w->buffers[i].buffer == buffer) {
            w->buffers[i].busy = false;
        }
    }
    if (w->pending_rgba) {
        commit_frame(w, w->pending_rgba);
    }
}

static const struct wl_buffer_listener buffer_listener = {buffer_release};

static bool create_buffers(ShimmyLinuxWindow *w, char *err, size_t err_cap)
{
    if (w->width <= 0 || w->height <= 0 || w->width > 16384 || w->height > 16384 / WL_BUFFER_COUNT) {
        shimmy_format_clip(err, err_cap, "cannot show a window of %d by %d pixels", w->width, w->height);
        return false;
    }
    size_t stride = (size_t)w->width * 4u;
    size_t one = stride * (size_t)w->height;
    w->shm_size = one * WL_BUFFER_COUNT;
    w->shm_fd = memfd_create("shimmy-wl-shm", MFD_CLOEXEC);
    if (w->shm_fd < 0 || ftruncate(w->shm_fd, (off_t)w->shm_size) != 0) {
        shimmy_format_clip(err, err_cap, "cannot create shared memory: %s", strerror(errno));
        return false;
    }
    void *data = mmap(NULL, w->shm_size, PROT_READ | PROT_WRITE, MAP_SHARED, w->shm_fd, 0);
    if (data == MAP_FAILED) {
        shimmy_format_clip(err, err_cap, "cannot map shared memory: %s", strerror(errno));
        return false;
    }
    w->shm_data = (uint8_t *)data;
    w->pool = wl_shm_create_pool(w->shm, w->shm_fd, (int32_t)w->shm_size);
    for (int i = 0; i < WL_BUFFER_COUNT; ++i) {
        w->buffers[i].pixels = w->shm_data + one * (size_t)i;
        w->buffers[i].buffer = wl_shm_pool_create_buffer(w->pool, (int32_t)(one * (size_t)i), w->width, w->height,
                                                         (int32_t)stride, WL_SHM_FORMAT_XRGB8888);
        wl_buffer_add_listener(w->buffers[i].buffer, &buffer_listener, w);
    }
    return true;
}

/* ---- xdg-shell ---- */

static void wm_base_ping(void *data, struct xdg_wm_base *base, uint32_t serial)
{
    (void)data;
    xdg_wm_base_pong(base, serial);
}

static const struct xdg_wm_base_listener wm_base_listener = {wm_base_ping};

static void xdg_surface_configure(void *data, struct xdg_surface *xs, uint32_t serial)
{
    ShimmyLinuxWindow *w = (ShimmyLinuxWindow *)data;
    xdg_surface_ack_configure(xs, serial);
    w->configured = true;
    emit_simple(w, SHIMMY_LEV_EXPOSE);
}

static const struct xdg_surface_listener xdg_surface_listener = {xdg_surface_configure};

static void toplevel_configure(void *data, struct xdg_toplevel *t, int32_t width, int32_t height,
                               struct wl_array *states)
{
    (void)data;
    (void)t;
    (void)width;
    (void)height;
    (void)states;
}

static void toplevel_close(void *data, struct xdg_toplevel *t)
{
    (void)t;
    emit_simple((ShimmyLinuxWindow *)data, SHIMMY_LEV_CLOSE);
}

static void toplevel_configure_bounds(void *data, struct xdg_toplevel *t, int32_t width, int32_t height)
{
    (void)data;
    (void)t;
    (void)width;
    (void)height;
}

static void toplevel_wm_capabilities(void *data, struct xdg_toplevel *t, struct wl_array *caps)
{
    (void)data;
    (void)t;
    (void)caps;
}

static const struct xdg_toplevel_listener toplevel_listener = {
    toplevel_configure,
    toplevel_close,
    toplevel_configure_bounds,
    toplevel_wm_capabilities,
};

static void exported_handle(void *data, struct zxdg_exported_v2 *exported, const char *handle)
{
    (void)exported;
    ShimmyLinuxWindow *w = (ShimmyLinuxWindow *)data;
    int n = snprintf(w->export_handle, sizeof w->export_handle, "wayland:%s", handle);
    if (n < 0 || (size_t)n >= sizeof w->export_handle) {
        w->export_handle[0] = '\0'; /* A cut handle names no window. */
    }
}

static const struct zxdg_exported_v2_listener exported_listener = {exported_handle};

/* ---- pointer ---- */

static void set_cursor(ShimmyLinuxWindow *w, uint32_t serial)
{
    struct wl_cursor_image *img = (w->hand && w->hand_image) ? w->hand_image : w->cursor_image;
    if (!w->pointer || !img || !w->cursor_surface) {
        return;
    }
    struct wl_buffer *buf = wl_cursor_image_get_buffer(img);
    if (!buf) {
        return;
    }
    wl_pointer_set_cursor(w->pointer, serial, w->cursor_surface, (int32_t)img->hotspot_x, (int32_t)img->hotspot_y);
    wl_surface_attach(w->cursor_surface, buf, 0, 0);
    wl_surface_damage(w->cursor_surface, 0, 0, (int32_t)img->width, (int32_t)img->height);
    wl_surface_commit(w->cursor_surface);
}

static void wl_set_pointer_hand(ShimmyLinuxWindow *w, bool hand)
{
    if (!w || w->hand == hand) {
        return;
    }
    w->hand = hand;
    if (w->pointer_inside) {
        set_cursor(w, w->enter_serial);
    }
}

static void pointer_enter(void *data, struct wl_pointer *p, uint32_t serial, struct wl_surface *surface,
                          wl_fixed_t sx, wl_fixed_t sy)
{
    (void)p;
    (void)surface;
    ShimmyLinuxWindow *w = (ShimmyLinuxWindow *)data;
    w->pointer_x = wl_fixed_to_int(sx);
    w->pointer_y = wl_fixed_to_int(sy);
    w->pointer_inside = true;
    w->enter_serial = serial;
    set_cursor(w, serial);
}

static void pointer_leave(void *data, struct wl_pointer *p, uint32_t serial, struct wl_surface *surface)
{
    (void)p;
    (void)serial;
    (void)surface;
    ShimmyLinuxWindow *w = (ShimmyLinuxWindow *)data;
    w->pointer_inside = false;
    ShimmyLinuxEvent ev;
    memset(&ev, 0, sizeof ev);
    ev.type = SHIMMY_LEV_POINTER_MOTION;
    ev.x = -1;
    ev.y = -1;
    emit(w, &ev);
}

static void pointer_motion(void *data, struct wl_pointer *p, uint32_t time, wl_fixed_t sx, wl_fixed_t sy)
{
    (void)p;
    (void)time;
    ShimmyLinuxWindow *w = (ShimmyLinuxWindow *)data;
    w->pointer_x = wl_fixed_to_int(sx);
    w->pointer_y = wl_fixed_to_int(sy);
    ShimmyLinuxEvent ev;
    memset(&ev, 0, sizeof ev);
    ev.type = SHIMMY_LEV_POINTER_MOTION;
    ev.x = w->pointer_x;
    ev.y = w->pointer_y;
    emit(w, &ev);
}

static void pointer_button(void *data, struct wl_pointer *p, uint32_t serial, uint32_t time, uint32_t button,
                           uint32_t state)
{
    (void)p;
    (void)time;
    ShimmyLinuxWindow *w = (ShimmyLinuxWindow *)data;
    if (state != WL_POINTER_BUTTON_STATE_PRESSED) {
        return;
    }
    int mapped = 0;
    if (button == BTN_LEFT) {
        mapped = SHIMMY_BUTTON_PRIMARY;
    } else if (button == BTN_MIDDLE) {
        mapped = SHIMMY_BUTTON_MIDDLE;
    } else if (button == BTN_RIGHT) {
        mapped = SHIMMY_BUTTON_SECONDARY;
    }
    if (!mapped) {
        return;
    }
    w->press_serial = serial;
    w->input_serial = serial;
    ShimmyLinuxEvent ev;
    memset(&ev, 0, sizeof ev);
    ev.type = SHIMMY_LEV_POINTER_BUTTON;
    ev.button = mapped;
    ev.x = w->pointer_x;
    ev.y = w->pointer_y;
    emit(w, &ev);
}

static void pointer_axis(void *data, struct wl_pointer *p, uint32_t time, uint32_t axis, wl_fixed_t value)
{
    (void)p;
    (void)time;
    ShimmyLinuxWindow *w = (ShimmyLinuxWindow *)data;
    if (axis != WL_POINTER_AXIS_VERTICAL_SCROLL) {
        return;
    }
    w->scroll_acc += wl_fixed_to_double(value);
    while (w->scroll_acc >= WL_SCROLL_STEP || w->scroll_acc <= -WL_SCROLL_STEP) {
        ShimmyLinuxEvent ev;
        memset(&ev, 0, sizeof ev);
        ev.type = SHIMMY_LEV_SCROLL;
        ev.scroll = (w->scroll_acc > 0) ? 1 : -1;
        ev.x = w->pointer_x;
        ev.y = w->pointer_y;
        w->scroll_acc -= (w->scroll_acc > 0) ? WL_SCROLL_STEP : -WL_SCROLL_STEP;
        emit(w, &ev);
    }
}

static void pointer_frame(void *data, struct wl_pointer *p)
{
    (void)data;
    (void)p;
}

static void pointer_axis_source(void *data, struct wl_pointer *p, uint32_t source)
{
    (void)data;
    (void)p;
    (void)source;
}

static void pointer_axis_stop(void *data, struct wl_pointer *p, uint32_t time, uint32_t axis)
{
    (void)p;
    (void)time;
    if (axis == WL_POINTER_AXIS_VERTICAL_SCROLL) {
        ((ShimmyLinuxWindow *)data)->scroll_acc = 0.0;
    }
}

static void pointer_axis_discrete(void *data, struct wl_pointer *p, uint32_t axis, int32_t discrete)
{
    (void)data;
    (void)p;
    (void)axis;
    (void)discrete;
}

static void pointer_axis_value120(void *data, struct wl_pointer *p, uint32_t axis, int32_t value120)
{
    (void)data;
    (void)p;
    (void)axis;
    (void)value120;
}

static void pointer_axis_relative_direction(void *data, struct wl_pointer *p, uint32_t axis, uint32_t direction)
{
    (void)data;
    (void)p;
    (void)axis;
    (void)direction;
}

static const struct wl_pointer_listener pointer_listener = {
    pointer_enter,
    pointer_leave,
    pointer_motion,
    pointer_button,
    pointer_axis,
    pointer_frame,
    pointer_axis_source,
    pointer_axis_stop,
    pointer_axis_discrete,
    pointer_axis_value120,
    pointer_axis_relative_direction,
};

/* ---- keyboard ---- */

static void stop_repeat(ShimmyLinuxWindow *w)
{
    w->repeat_key = 0;
    if (w->timer_fd >= 0) {
        struct itimerspec off;
        memset(&off, 0, sizeof off);
        timerfd_settime(w->timer_fd, 0, &off, NULL);
    }
}

static void emit_key(ShimmyLinuxWindow *w, uint32_t keycode)
{
    if (!w->xkb_state) {
        return;
    }
    xkb_keysym_t sym = xkb_state_key_get_one_sym(w->xkb_state, keycode);
    ShimmyLinuxEvent ev;
    memset(&ev, 0, sizeof ev);
    switch (sym) {
    case XKB_KEY_Escape:
        ev.key = SHIMMY_KEY_ESCAPE;
        break;
    case XKB_KEY_Return:
    case XKB_KEY_KP_Enter:
        ev.key = SHIMMY_KEY_RETURN;
        break;
    case XKB_KEY_BackSpace:
        ev.key = SHIMMY_KEY_BACKSPACE;
        break;
    case XKB_KEY_Up:
    case XKB_KEY_KP_Up:
        ev.key = SHIMMY_KEY_UP;
        break;
    case XKB_KEY_Down:
    case XKB_KEY_KP_Down:
        ev.key = SHIMMY_KEY_DOWN;
        break;
    case XKB_KEY_Tab:
    case XKB_KEY_ISO_Left_Tab:
        ev.key = SHIMMY_KEY_TAB;
        break;
    default:
        break;
    }
    if (ev.key != SHIMMY_KEY_NONE) {
        ev.type = SHIMMY_LEV_KEY;
        emit(w, &ev);
        return;
    }
    int n = xkb_state_key_get_utf8(w->xkb_state, keycode, ev.text, sizeof ev.text);
    if (n <= 0 || (size_t)n >= sizeof ev.text) {
        return;
    }
    if ((unsigned char)ev.text[0] < 0x20u || ev.text[0] == 0x7F) {
        return;
    }
    ev.type = SHIMMY_LEV_TEXT;
    emit(w, &ev);
}

static void keyboard_keymap(void *data, struct wl_keyboard *k, uint32_t format, int32_t fd, uint32_t size)
{
    (void)k;
    ShimmyLinuxWindow *w = (ShimmyLinuxWindow *)data;
    if (format != WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1 || !w->xkb) {
        close(fd);
        return;
    }
    char *map = (char *)mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (map == MAP_FAILED) {
        return;
    }
    struct xkb_keymap *keymap = xkb_keymap_new_from_buffer(w->xkb, map, strnlen(map, size), XKB_KEYMAP_FORMAT_TEXT_V1,
                                                           XKB_KEYMAP_COMPILE_NO_FLAGS);
    munmap(map, size);
    if (!keymap) {
        return;
    }
    struct xkb_state *state = xkb_state_new(keymap);
    if (!state) {
        xkb_keymap_unref(keymap);
        return;
    }
    xkb_state_unref(w->xkb_state);
    xkb_keymap_unref(w->keymap);
    w->keymap = keymap;
    w->xkb_state = state;
}

static void keyboard_enter(void *data, struct wl_keyboard *k, uint32_t serial, struct wl_surface *surface,
                           struct wl_array *keys)
{
    (void)data;
    (void)k;
    (void)serial;
    (void)surface;
    (void)keys;
}

static void keyboard_leave(void *data, struct wl_keyboard *k, uint32_t serial, struct wl_surface *surface)
{
    (void)k;
    (void)serial;
    (void)surface;
    stop_repeat((ShimmyLinuxWindow *)data);
}

static void keyboard_key(void *data, struct wl_keyboard *k, uint32_t serial, uint32_t time, uint32_t key,
                         uint32_t state)
{
    (void)k;
    (void)time;
    ShimmyLinuxWindow *w = (ShimmyLinuxWindow *)data;
    uint32_t keycode = key + 8u;
    if (state == WL_KEYBOARD_KEY_STATE_RELEASED) {
        if (w->repeat_key == keycode) {
            stop_repeat(w);
        }
        return;
    }
    w->input_serial = serial;
    emit_key(w, keycode);
    if (w->keymap && xkb_keymap_key_repeats(w->keymap, keycode) && w->repeat_rate > 0 && w->timer_fd >= 0) {
        w->repeat_key = keycode;
        /* A zero it_value disarms a timerfd, so a zero delay still waits one millisecond. */
        int32_t delay_ms = w->repeat_delay > 0 ? w->repeat_delay : 1;
        struct itimerspec ts;
        memset(&ts, 0, sizeof ts);
        ts.it_value.tv_sec = delay_ms / 1000;
        ts.it_value.tv_nsec = (long)(delay_ms % 1000) * 1000000L;
        long interval_ns = 1000000000L / w->repeat_rate;
        ts.it_interval.tv_sec = interval_ns / 1000000000L;
        ts.it_interval.tv_nsec = interval_ns % 1000000000L;
        timerfd_settime(w->timer_fd, 0, &ts, NULL);
    }
}

static void keyboard_modifiers(void *data, struct wl_keyboard *k, uint32_t serial, uint32_t depressed,
                               uint32_t latched, uint32_t locked, uint32_t group)
{
    (void)k;
    (void)serial;
    ShimmyLinuxWindow *w = (ShimmyLinuxWindow *)data;
    if (w->xkb_state) {
        xkb_state_update_mask(w->xkb_state, depressed, latched, locked, 0, 0, group);
    }
}

static void keyboard_repeat_info(void *data, struct wl_keyboard *k, int32_t rate, int32_t delay)
{
    (void)k;
    ShimmyLinuxWindow *w = (ShimmyLinuxWindow *)data;
    w->repeat_rate = rate;
    w->repeat_delay = delay;
}

static const struct wl_keyboard_listener keyboard_listener = {
    keyboard_keymap,
    keyboard_enter,
    keyboard_leave,
    keyboard_key,
    keyboard_modifiers,
    keyboard_repeat_info,
};

/* ---- seat and registry ---- */

static void seat_capabilities(void *data, struct wl_seat *seat, uint32_t caps)
{
    ShimmyLinuxWindow *w = (ShimmyLinuxWindow *)data;
    bool has_pointer = (caps & (uint32_t)WL_SEAT_CAPABILITY_POINTER) != 0;
    bool has_keyboard = (caps & (uint32_t)WL_SEAT_CAPABILITY_KEYBOARD) != 0;
    if (has_pointer && !w->pointer) {
        w->pointer = wl_seat_get_pointer(seat);
        wl_pointer_add_listener(w->pointer, &pointer_listener, w);
    } else if (!has_pointer && w->pointer) {
        wl_pointer_destroy(w->pointer);
        w->pointer = NULL;
    }
    if (has_keyboard && !w->keyboard) {
        w->keyboard = wl_seat_get_keyboard(seat);
        wl_keyboard_add_listener(w->keyboard, &keyboard_listener, w);
    } else if (!has_keyboard && w->keyboard) {
        stop_repeat(w);
        wl_keyboard_destroy(w->keyboard);
        w->keyboard = NULL;
    }
}

static void seat_name(void *data, struct wl_seat *seat, const char *name)
{
    (void)data;
    (void)seat;
    (void)name;
}

static const struct wl_seat_listener seat_listener = {seat_capabilities, seat_name};

static uint32_t min_u32(uint32_t a, uint32_t b)
{
    return a < b ? a : b;
}

static void registry_global(void *data, struct wl_registry *reg, uint32_t name, const char *iface, uint32_t version)
{
    ShimmyLinuxWindow *w = (ShimmyLinuxWindow *)data;
    if (strcmp(iface, wl_compositor_interface.name) == 0 && !w->compositor) {
        w->compositor_version = min_u32(version, 4);
        w->compositor = wl_registry_bind(reg, name, &wl_compositor_interface, w->compositor_version);
    } else if (strcmp(iface, wl_shm_interface.name) == 0 && !w->shm) {
        w->shm = wl_registry_bind(reg, name, &wl_shm_interface, 1);
    } else if (strcmp(iface, xdg_wm_base_interface.name) == 0 && !w->wm_base) {
        w->wm_base = wl_registry_bind(reg, name, &xdg_wm_base_interface, 1);
        xdg_wm_base_add_listener(w->wm_base, &wm_base_listener, w);
    } else if (strcmp(iface, wl_seat_interface.name) == 0 && !w->seat) {
        w->seat = wl_registry_bind(reg, name, &wl_seat_interface, min_u32(version, 5));
        wl_seat_add_listener(w->seat, &seat_listener, w);
    } else if (strcmp(iface, zxdg_decoration_manager_v1_interface.name) == 0 && !w->deco_manager) {
        w->deco_manager = wl_registry_bind(reg, name, &zxdg_decoration_manager_v1_interface, 1);
    } else if (strcmp(iface, zxdg_exporter_v2_interface.name) == 0 && !w->exporter) {
        w->exporter = wl_registry_bind(reg, name, &zxdg_exporter_v2_interface, 1);
    } else if (strcmp(iface, wl_data_device_manager_interface.name) == 0 && !w->ddm) {
        w->ddm_version = min_u32(version, 3);
        w->ddm = wl_registry_bind(reg, name, &wl_data_device_manager_interface, w->ddm_version);
    }
}

static void registry_global_remove(void *data, struct wl_registry *reg, uint32_t name)
{
    (void)data;
    (void)reg;
    (void)name;
}

static const struct wl_registry_listener registry_listener = {registry_global, registry_global_remove};

/* ---- clipboard ---- */

static const char *const k_text_mimes[] = {"text/plain;charset=utf-8", "UTF8_STRING", "text/plain", "TEXT", "STRING"};

static void clip_forget(ShimmyLinuxWindow *w)
{
    if (w->clip_source) {
        wl_data_source_destroy(w->clip_source);
        w->clip_source = NULL;
    }
    free(w->clip_text);
    w->clip_text = NULL;
    w->clip_len = 0;
}

static void source_target(void *data, struct wl_data_source *s, const char *mime)
{
    (void)data;
    (void)s;
    (void)mime;
}

static int64_t now_ms(void)
{
    struct timespec ts = {0, 0};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

bool shimmy_linux_write_pipe(int fd, const char *text, size_t size, int timeout_ms)
{
    int flags = fcntl(fd, F_GETFL);
    if (flags < 0 || fcntl(fd, F_SETFL, (int)((unsigned)flags | (unsigned)O_NONBLOCK)) != 0) {
        return false;
    }
    sigset_t pipe_only;
    sigset_t before;
    sigemptyset(&pipe_only);
    sigaddset(&pipe_only, SIGPIPE);
    if (pthread_sigmask(SIG_BLOCK, &pipe_only, &before) != 0) {
        return false;
    }
    int64_t deadline = now_ms() + timeout_ms;
    int cause = 0;
    while (size > 0 && cause == 0) {
        ssize_t n = write(fd, text, size);
        if (n >= 0) {
            text += n;
            size -= (size_t)n;
        } else if (errno == EAGAIN) {
            int64_t left = deadline - now_ms();
            struct pollfd wait = {fd, POLLOUT, 0};
            int ready = left > 0 ? poll(&wait, 1, (int)left) : 0;
            if (ready == 0) {
                cause = ETIMEDOUT;
            } else if (ready < 0 && errno != EINTR) {
                cause = errno;
            }
        } else if (errno != EINTR) {
            cause = errno;
        }
    }
    if (cause == EPIPE) {
        /* Takes the signal this write raised, so unblocking does not deliver it. */
        struct timespec none = {0, 0};
        while (sigtimedwait(&pipe_only, NULL, &none) < 0 && errno == EINTR) {
        }
    }
    pthread_sigmask(SIG_SETMASK, &before, NULL);
    return size == 0;
}

static void source_send(void *data, struct wl_data_source *s, const char *mime, int32_t fd)
{
    (void)mime;
    ShimmyLinuxWindow *w = (ShimmyLinuxWindow *)data;
    if (s == w->clip_source && w->clip_text &&
        !shimmy_linux_write_pipe(fd, w->clip_text, w->clip_len, WL_CLIP_TIMEOUT_MS)) {
        (void)fprintf(stderr, "clipboard: the receiving program did not read all of the text\n");
    }
    close(fd);
}

static void source_cancelled(void *data, struct wl_data_source *s)
{
    ShimmyLinuxWindow *w = (ShimmyLinuxWindow *)data;
    if (s == w->clip_source) {
        clip_forget(w);
    } else {
        wl_data_source_destroy(s);
    }
}

static void source_dnd_drop_performed(void *data, struct wl_data_source *s)
{
    (void)data;
    (void)s;
}

static void source_dnd_finished(void *data, struct wl_data_source *s)
{
    (void)data;
    (void)s;
}

static void source_action(void *data, struct wl_data_source *s, uint32_t action)
{
    (void)data;
    (void)s;
    (void)action;
}

static const struct wl_data_source_listener source_listener = {
    source_target, source_send, source_cancelled, source_dnd_drop_performed, source_dnd_finished, source_action,
};

/* The dialog never reads the clipboard or accepts drops, so every incoming offer is released. */
static void device_data_offer(void *data, struct wl_data_device *d, struct wl_data_offer *offer)
{
    (void)data;
    (void)d;
    (void)offer;
}

static void device_enter(void *data, struct wl_data_device *d, uint32_t serial, struct wl_surface *surface,
                         wl_fixed_t x, wl_fixed_t y, struct wl_data_offer *offer)
{
    (void)data;
    (void)d;
    (void)serial;
    (void)surface;
    (void)x;
    (void)y;
    if (offer) {
        wl_data_offer_destroy(offer);
    }
}

static void device_leave(void *data, struct wl_data_device *d)
{
    (void)data;
    (void)d;
}

static void device_motion(void *data, struct wl_data_device *d, uint32_t time, wl_fixed_t x, wl_fixed_t y)
{
    (void)data;
    (void)d;
    (void)time;
    (void)x;
    (void)y;
}

static void device_drop(void *data, struct wl_data_device *d)
{
    (void)data;
    (void)d;
}

static void device_selection(void *data, struct wl_data_device *d, struct wl_data_offer *offer)
{
    (void)data;
    (void)d;
    if (offer) {
        wl_data_offer_destroy(offer);
    }
}

static const struct wl_data_device_listener device_listener = {
    device_data_offer, device_enter, device_leave, device_motion, device_drop, device_selection,
};

static bool wl_set_clipboard(ShimmyLinuxWindow *w, const char *text, char *err, size_t err_cap)
{
    if (!w->ddm || !w->seat) {
        shimmy_format_clip(err, err_cap, "the compositor offers no wl_data_device_manager");
        return false;
    }
    if (!w->data_device) {
        w->data_device = wl_data_device_manager_get_data_device(w->ddm, w->seat);
        wl_data_device_add_listener(w->data_device, &device_listener, w);
    }
    if (!w->input_serial) {
        shimmy_format_clip(err, err_cap, "no input event has reached the window yet");
        return false;
    }
    clip_forget(w);
    size_t len = strlen(text ? text : "");
    w->clip_text = (char *)malloc(len + 1);
    if (!w->clip_text) {
        shimmy_format_clip(err, err_cap, "out of memory");
        return false;
    }
    memcpy(w->clip_text, text ? text : "", len + 1);
    w->clip_len = len;
    w->clip_source = wl_data_device_manager_create_data_source(w->ddm);
    wl_data_source_add_listener(w->clip_source, &source_listener, w);
    for (size_t i = 0; i < sizeof k_text_mimes / sizeof k_text_mimes[0]; ++i) {
        wl_data_source_offer(w->clip_source, k_text_mimes[i]);
    }
    wl_data_device_set_selection(w->data_device, w->clip_source, w->input_serial);
    wl_display_flush(w->display);
    return true;
}

/* ---- vtable ---- */

static void wl_close_window(ShimmyLinuxWindow *w)
{
    if (!w) {
        return;
    }
    stop_repeat(w);
    clip_forget(w);
    if (w->data_device) {
        if (w->ddm_version >= 2) {
            wl_data_device_release(w->data_device);
        } else {
            wl_data_device_destroy(w->data_device);
        }
    }
    if (w->ddm) {
        wl_data_device_manager_destroy(w->ddm);
    }
    for (int i = 0; i < WL_BUFFER_COUNT; ++i) {
        if (w->buffers[i].buffer) {
            wl_buffer_destroy(w->buffers[i].buffer);
        }
    }
    if (w->pool) {
        wl_shm_pool_destroy(w->pool);
    }
    if (w->shm_data) {
        munmap(w->shm_data, w->shm_size);
    }
    if (w->shm_fd >= 0) {
        close(w->shm_fd);
    }
    if (w->exported) {
        zxdg_exported_v2_destroy(w->exported);
    }
    if (w->deco) {
        zxdg_toplevel_decoration_v1_destroy(w->deco);
    }
    if (w->toplevel) {
        xdg_toplevel_destroy(w->toplevel);
    }
    if (w->xdg_surface) {
        xdg_surface_destroy(w->xdg_surface);
    }
    if (w->surface) {
        wl_surface_destroy(w->surface);
    }
    if (w->cursor_surface) {
        wl_surface_destroy(w->cursor_surface);
    }
    if (w->cursor_theme) {
        wl_cursor_theme_destroy(w->cursor_theme);
    }
    if (w->pointer) {
        wl_pointer_destroy(w->pointer);
    }
    if (w->keyboard) {
        wl_keyboard_destroy(w->keyboard);
    }
    if (w->seat) {
        wl_seat_destroy(w->seat);
    }
    if (w->exporter) {
        zxdg_exporter_v2_destroy(w->exporter);
    }
    if (w->deco_manager) {
        zxdg_decoration_manager_v1_destroy(w->deco_manager);
    }
    if (w->wm_base) {
        xdg_wm_base_destroy(w->wm_base);
    }
    if (w->shm) {
        wl_shm_destroy(w->shm);
    }
    if (w->compositor) {
        wl_compositor_destroy(w->compositor);
    }
    if (w->registry) {
        wl_registry_destroy(w->registry);
    }
    if (w->display) {
        wl_display_flush(w->display);
        wl_display_disconnect(w->display);
    }
    xkb_state_unref(w->xkb_state);
    xkb_keymap_unref(w->keymap);
    xkb_context_unref(w->xkb);
    if (w->timer_fd >= 0) {
        close(w->timer_fd);
    }
    if (w->epoll_fd >= 0) {
        close(w->epoll_fd);
    }
    free(w);
}

static ShimmyLinuxWindow *wl_open_window(const ShimmyLinuxWindowConfig *cfg, char *err, size_t err_cap)
{
    ShimmyLinuxWindow *w = (ShimmyLinuxWindow *)calloc(1, sizeof *w);
    if (!w) {
        shimmy_format_clip(err, err_cap, "out of memory");
        return NULL;
    }
    w->on_event = cfg->on_event;
    w->userdata = cfg->userdata;
    w->width = cfg->width;
    w->height = cfg->height;
    w->shm_fd = -1;
    w->timer_fd = -1;
    w->epoll_fd = -1;
    w->repeat_rate = 25;
    w->repeat_delay = 600;

    /* The keymap can arrive with the first events, so the keyboard context is ready before them. */
    w->xkb = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    if (!w->xkb) {
        shimmy_format_clip(err, err_cap, "xkbcommon did not start");
        wl_close_window(w);
        return NULL;
    }
    w->display = wl_display_connect(NULL);
    if (!w->display) {
        const char *name = getenv("WAYLAND_DISPLAY");
        shimmy_format_clip(err, err_cap, "cannot connect to compositor socket %s: %s", (name && name[0]) ? name : "wayland-0",
                           strerror(errno));
        wl_close_window(w);
        return NULL;
    }
    w->registry = wl_display_get_registry(w->display);
    wl_registry_add_listener(w->registry, &registry_listener, w);
    /* The first pass names the globals and the second delivers their first events. */
    for (int pass = 0; pass < 2; ++pass) {
        if (wl_display_roundtrip(w->display) < 0) {
            shimmy_format_clip(err, err_cap, "compositor closed the connection during setup");
            wl_close_window(w);
            return NULL;
        }
    }
    if (!w->compositor || !w->shm || !w->wm_base) {
        shimmy_format_clip(err, err_cap, "compositor lacks %s", !w->compositor ? "wl_compositor"
                                                       : !w->shm    ? "wl_shm"
                                                                    : "xdg_wm_base (xdg-shell)");
        wl_close_window(w);
        return NULL;
    }

    w->timer_fd = timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC | TFD_NONBLOCK);
    w->epoll_fd = epoll_create1(EPOLL_CLOEXEC);
    struct epoll_event on_display;
    struct epoll_event on_timer;
    memset(&on_display, 0, sizeof on_display);
    memset(&on_timer, 0, sizeof on_timer);
    on_display.events = EPOLLIN;
    on_display.data.u32 = 0;
    on_timer.events = EPOLLIN;
    on_timer.data.u32 = 1;
    if (w->timer_fd < 0 || w->epoll_fd < 0 ||
        epoll_ctl(w->epoll_fd, EPOLL_CTL_ADD, wl_display_get_fd(w->display), &on_display) != 0 ||
        epoll_ctl(w->epoll_fd, EPOLL_CTL_ADD, w->timer_fd, &on_timer) != 0) {
        shimmy_format_clip(err, err_cap, "cannot wait for window events: %s", strerror(errno));
        wl_close_window(w);
        return NULL;
    }

    w->cursor_theme = wl_cursor_theme_load(NULL, WL_CURSOR_SIZE, w->shm);
    if (w->cursor_theme) {
        struct wl_cursor *c = wl_cursor_theme_get_cursor(w->cursor_theme, "left_ptr");
        if (!c) {
            c = wl_cursor_theme_get_cursor(w->cursor_theme, "default");
        }
        if (c && c->image_count > 0) {
            w->cursor_image = c->images[0];
            w->cursor_surface = wl_compositor_create_surface(w->compositor);
        }
        /* The pointing hand, under its freedesktop name first, then the X cursor font names. */
        static const char *const hand_names[] = {"pointer", "hand2", "hand1", "pointing_hand"};
        for (size_t i = 0; i < sizeof hand_names / sizeof hand_names[0] && !w->hand_image; ++i) {
            struct wl_cursor *h = wl_cursor_theme_get_cursor(w->cursor_theme, hand_names[i]);
            if (h && h->image_count > 0) {
                w->hand_image = h->images[0];
            }
        }
    }

    w->surface = wl_compositor_create_surface(w->compositor);
    w->xdg_surface = xdg_wm_base_get_xdg_surface(w->wm_base, w->surface);
    xdg_surface_add_listener(w->xdg_surface, &xdg_surface_listener, w);
    w->toplevel = xdg_surface_get_toplevel(w->xdg_surface);
    xdg_toplevel_add_listener(w->toplevel, &toplevel_listener, w);
    xdg_toplevel_set_title(w->toplevel, cfg->title ? cfg->title : "Setup");
    if (cfg->app_id) {
        xdg_toplevel_set_app_id(w->toplevel, cfg->app_id);
    }
    xdg_toplevel_set_min_size(w->toplevel, w->width, w->height);
    xdg_toplevel_set_max_size(w->toplevel, w->width, w->height);
    if (w->deco_manager) {
        w->deco = zxdg_decoration_manager_v1_get_toplevel_decoration(w->deco_manager, w->toplevel);
        zxdg_toplevel_decoration_v1_set_mode(w->deco, ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
    }
    if (w->exporter) {
        w->exported = zxdg_exporter_v2_export_toplevel(w->exporter, w->surface);
        zxdg_exported_v2_add_listener(w->exported, &exported_listener, w);
    }
    wl_surface_commit(w->surface);

    if (!create_buffers(w, err, err_cap)) {
        wl_close_window(w);
        return NULL;
    }
    while (!w->configured) {
        if (wl_display_dispatch(w->display) < 0) {
            shimmy_format_clip(err, err_cap, "compositor closed the connection before the first configure");
            wl_close_window(w);
            return NULL;
        }
    }
    return w;
}

static int wl_wait_fd(ShimmyLinuxWindow *w)
{
    return w->epoll_fd;
}

static ShimmyLinuxWait wl_prepare_wait(ShimmyLinuxWindow *w)
{
    int dispatched = 0;
    while (wl_display_prepare_read(w->display) != 0) {
        int n = wl_display_dispatch_pending(w->display);
        if (n < 0) {
            return SHIMMY_WAIT_ERROR;
        }
        dispatched += n;
    }
    if (wl_display_flush(w->display) < 0 && errno != EAGAIN) {
        wl_display_cancel_read(w->display);
        return SHIMMY_WAIT_ERROR;
    }
    return dispatched > 0 ? SHIMMY_WAIT_READY : SHIMMY_WAIT_POLL;
}

static void fire_repeats(ShimmyLinuxWindow *w)
{
    uint64_t expirations = 0;
    if (read(w->timer_fd, &expirations, sizeof expirations) != (ssize_t)sizeof expirations) {
        return;
    }
    for (uint64_t i = 0; i < expirations && w->repeat_key; ++i) {
        emit_key(w, w->repeat_key);
    }
}

static bool wl_dispatch(ShimmyLinuxWindow *w)
{
    struct epoll_event ready[2];
    int n = epoll_wait(w->epoll_fd, ready, 2, 0);
    bool display_readable = false;
    bool timer_readable = false;
    for (int i = 0; i < n; ++i) {
        if (ready[i].data.u32 == 0) {
            display_readable = true;
        } else if (ready[i].data.u32 == 1) {
            timer_readable = true;
        }
    }
    if (display_readable) {
        if (wl_display_read_events(w->display) < 0) {
            return false;
        }
    } else {
        wl_display_cancel_read(w->display);
    }
    if (timer_readable) {
        fire_repeats(w);
    }
    if (wl_display_dispatch_pending(w->display) < 0) {
        return false;
    }
    return wl_display_get_error(w->display) == 0;
}

static bool wl_present(ShimmyLinuxWindow *w, const uint8_t *rgba, int width, int height)
{
    if (width != w->width || height != w->height) {
        return false;
    }
    commit_frame(w, rgba);
    return true;
}

static void wl_begin_move(ShimmyLinuxWindow *w)
{
    if (w->toplevel && w->seat && w->press_serial) {
        xdg_toplevel_move(w->toplevel, w->seat, w->press_serial);
    }
}

static bool wl_parent_handle(ShimmyLinuxWindow *w, char *out, size_t out_cap)
{
    if (!w->export_handle[0]) {
        return false;
    }
    int n = snprintf(out, out_cap, "%s", w->export_handle);
    return n > 0 && (size_t)n < out_cap;
}

static const ShimmyLinuxBackend g_wayland_backend = {
    .name = "wayland",
    .open = wl_open_window,
    .wait_fd = wl_wait_fd,
    .prepare_wait = wl_prepare_wait,
    .dispatch = wl_dispatch,
    .present = wl_present,
    .begin_move = wl_begin_move,
    .parent_handle = wl_parent_handle,
    .close = wl_close_window,
    .set_clipboard = wl_set_clipboard,
    .set_pointer_hand = wl_set_pointer_hand,
};

const ShimmyLinuxBackend *shimmy_linux_wayland_backend(void)
{
    return &g_wayland_backend;
}
