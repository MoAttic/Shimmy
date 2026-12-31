/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_RUNTIME_CLOCK_H
#define SHIMMY_RUNTIME_CLOCK_H
#include <stdbool.h>

/** Reads the monotonic clock in seconds. It is the clock callback of MoTechEngineConfig and
 * MoTechSessionConfig. user is not read. */
double shimmy_clock_now(void *user);
/** Sleeps until the deadline, in seconds of shimmy_clock_now. In a browser the frame callback is
 * paced by the display, so this returns at once. */
void shimmy_clock_sleep(double deadline);

/* One frame of the host loop. Return false to stop the loop. */
typedef bool (*ShimmyFrame)(void *arg, double now);
/** Runs frames until one returns false. On Emscripten this registers the frame with
 * emscripten_set_main_loop_arg and never returns to the caller (the browser owns the loop).
 * Elsewhere it loops in place and the frame paces itself with shimmy_clock_sleep. */
void shimmy_clock_run(ShimmyFrame frame, void *arg);
#endif
