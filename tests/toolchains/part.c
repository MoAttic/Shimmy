/* SPDX-License-Identifier: MIT */
/* The C part of the toolchain probe: the C library and its mathematics. */
#include <math.h>
#include <stdio.h>

int probe_part(char *out, size_t size, double value);

int probe_part(char *out, size_t size, double value)
{
    return snprintf(out, size, "%.3f", sqrt(value));
}
