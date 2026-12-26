/* SPDX-License-Identifier: MIT */

#include "shimmy/runtime/clock.h"

#include <SDL3/SDL_timer.h>

uint64_t shimmy_clock_now(void) { return SDL_GetTicksNS(); }

uint64_t shimmy_clock_advance(ShimmyClock *clock, uint64_t elapsed) {
    if (!clock->step) {
        return 0;
    }
    uint64_t count = elapsed / clock->step;
    uint64_t tail = elapsed % clock->step;
    uint64_t left = clock->step - clock->remainder;
    if (tail >= left) {
        count++;
        clock->remainder = tail - left;
    } else {
        clock->remainder += tail;
    }
    return count;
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
    if (!l->frame(l->arg, shimmy_clock_now()))
        emscripten_cancel_main_loop();
}

void shimmy_clock_sleep(uint64_t deadline_ns) { (void)deadline_ns; }

void shimmy_clock_run(ShimmyFrame frame, void *arg) {
    web_loop = (WebLoop){frame, arg};
    /* fps 0 follows requestAnimationFrame. The last argument keeps the caller's stack alive. */
    emscripten_set_main_loop_arg(web_tick, &web_loop, 0, 1);
}
#else
void shimmy_clock_sleep(uint64_t deadline_ns) {
    uint64_t now = shimmy_clock_now();
    if (deadline_ns > now) {
        SDL_DelayNS(deadline_ns - now);
    }
}

void shimmy_clock_run(ShimmyFrame frame, void *arg) {
    while (frame(arg, shimmy_clock_now())) {
    }
}
#endif
