/* SPDX-License-Identifier: MIT */

#include "shimmy/runtime/clock.h"

#include <SDL3/SDL_timer.h>

uint64_t shimmy_clock_now(void) { return SDL_GetTicksNS(); }

uint64_t shimmy_clock_advance(ShimmyClock *clock, uint64_t elapsed) {
    if (!clock->step)
        return 0;
    uint64_t count = elapsed / clock->step;
    uint64_t tail = elapsed % clock->step;
    uint64_t left = clock->step - clock->remainder;
    if (tail >= left) {
        count++;
        clock->remainder = tail - left;
    } else
        clock->remainder += tail;
    return count;
}

void shimmy_clock_sleep(uint64_t deadline_ns) {
    uint64_t now = shimmy_clock_now();
    if (deadline_ns > now)
        SDL_DelayNS(deadline_ns - now);
}
