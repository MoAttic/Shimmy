/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_RUNTIME_CLOCK_H
#define SHIMMY_RUNTIME_CLOCK_H
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    uint64_t step, remainder;
} ShimmyClock;

uint64_t shimmy_clock_now(void);
/* Initialize with {step_ns, 0}. Returns whole steps for a supplied delta. */
uint64_t shimmy_clock_advance(ShimmyClock *clock, uint64_t elapsed);
void shimmy_clock_sleep(uint64_t deadline_ns);
#ifdef __cplusplus
}
#endif
#endif
