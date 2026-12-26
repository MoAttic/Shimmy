/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_RUNTIME_CLOCK_H
#define SHIMMY_RUNTIME_CLOCK_H
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif
/** Fixed step accumulator that keeps the unused part of each delta. */
typedef struct {
    uint64_t step, remainder;
} ShimmyClock;

/** Reads the monotonic clock in nanoseconds. */
uint64_t shimmy_clock_now(void);
/** Initialize with {step_ns, 0}. Returns whole steps for a supplied delta. */
uint64_t shimmy_clock_advance(ShimmyClock *clock, uint64_t elapsed);
/** Sleeps until the deadline. In a browser the frame callback is paced by the display, so this returns at once. */
void shimmy_clock_sleep(uint64_t deadline_ns);

/* One frame of the host loop. Return false to stop the loop. */
typedef bool (*ShimmyFrame)(void *arg, uint64_t now_ns);
/** Runs frames until one returns false. On Emscripten this registers the frame with
 * emscripten_set_main_loop_arg and never returns to the caller (the browser owns the loop).
 * Elsewhere it loops in place and the frame paces itself with shimmy_clock_sleep. */
void shimmy_clock_run(ShimmyFrame frame, void *arg);
#ifdef __cplusplus
}
#endif
#endif
