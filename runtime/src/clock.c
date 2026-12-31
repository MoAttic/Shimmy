/* SPDX-License-Identifier: MIT */

#include "shimmy/runtime/clock.h"

#include <SDL3/SDL_timer.h>

/** Nanoseconds in one second. */
static const double NS_PER_SECOND = 1e9;

double shimmy_clock_now(void *user) {
    (void)user;
    const Uint64 ns = SDL_GetTicksNS();
    return (double)ns / NS_PER_SECOND;
}

#ifdef __EMSCRIPTEN__
#include <emscripten.h>

/** Frame callback and argument the browser loop runs. */
typedef struct {
    ShimmyFrame frame;
    void *arg;
} WebLoop;

static WebLoop web_loop;

/** Runs one browser frame and cancels the loop on false. */
static void web_tick(void *loop) {
    WebLoop *l = loop;
    if (!l->frame(l->arg, shimmy_clock_now(NULL)))
        emscripten_cancel_main_loop();
}

void shimmy_clock_sleep(double deadline) { (void)deadline; }

void shimmy_clock_run(ShimmyFrame frame, void *arg) {
    web_loop = (WebLoop){frame, arg};
    /* fps 0 follows requestAnimationFrame. The last argument keeps the caller's stack alive. */
    emscripten_set_main_loop_arg(web_tick, &web_loop, 0, 1);
}
#else
void shimmy_clock_sleep(double deadline) {
    double wait = deadline - shimmy_clock_now(NULL);
    if (wait > 0) {
        SDL_DelayNS((Uint64)(wait * NS_PER_SECOND));
    }
}

void shimmy_clock_run(ShimmyFrame frame, void *arg) {
    while (frame(arg, shimmy_clock_now(NULL))) {
    }
}
#endif
