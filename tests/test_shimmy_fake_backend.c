/* SPDX-License-Identifier: MIT */
/* Fake display backend plugin for test_shimmy_linux_backend. It opens a window that needs no
 * display, records every present and closes on its first dispatch. */
#include "shimmy/linux_backend.h"

#include <stdlib.h>
#include <string.h>

#define FAKE_EXPORT __attribute__((visibility("default")))

typedef struct {
    int opens;
    int presents;
    int dispatches;
    int closes;
    int last_width;
    int last_height;
} FakeStats;

static FakeStats g_stats;

struct ShimmyLinuxWindow {
    ShimmyLinuxEventFn on_event;
    void *userdata;
};

static ShimmyLinuxWindow *fake_open(const ShimmyLinuxWindowConfig *cfg, char *err, size_t err_cap)
{
    (void)err;
    (void)err_cap;
    ShimmyLinuxWindow *w = (ShimmyLinuxWindow *)calloc(1, sizeof *w);
    if (!w)
        return NULL;
    w->on_event = cfg->on_event;
    w->userdata = cfg->userdata;
    g_stats.opens++;
    return w;
}

static int fake_wait_fd(ShimmyLinuxWindow *w)
{
    (void)w;
    return -1;
}

static ShimmyLinuxWait fake_prepare_wait(ShimmyLinuxWindow *w)
{
    (void)w;
    return SHIMMY_WAIT_READY;
}

static bool fake_dispatch(ShimmyLinuxWindow *w)
{
    g_stats.dispatches++;
    ShimmyLinuxEvent ev;
    memset(&ev, 0, sizeof ev);
    ev.type = SHIMMY_LEV_CLOSE;
    w->on_event(w->userdata, &ev);
    return true;
}

static bool fake_present(ShimmyLinuxWindow *w, const uint8_t *rgba, int width, int height)
{
    (void)w;
    (void)rgba;
    g_stats.presents++;
    g_stats.last_width = width;
    g_stats.last_height = height;
    return true;
}

static void fake_close(ShimmyLinuxWindow *w)
{
    g_stats.closes++;
    free(w);
}

static const ShimmyLinuxBackend g_fake = {
    SHIMMY_LINUX_BACKEND_ABI,
    "fake",
    fake_open,
    fake_wait_fd,
    fake_prepare_wait,
    fake_dispatch,
    fake_present,
    NULL,
    NULL,
    fake_close,
    NULL,
};

FAKE_EXPORT const ShimmyLinuxBackend *shimmy_linux_backend_entry(uint32_t abi)
{
    return abi == SHIMMY_LINUX_BACKEND_ABI ? &g_fake : NULL;
}

FAKE_EXPORT void test_fake_backend_stats(int out[6])
{
    out[0] = g_stats.opens;
    out[1] = g_stats.presents;
    out[2] = g_stats.dispatches;
    out[3] = g_stats.closes;
    out[4] = g_stats.last_width;
    out[5] = g_stats.last_height;
}
