/* SPDX-License-Identifier: MIT */
/* The host adapter of the runtime for the process environment. */
#ifndef SHIMMY_RUNTIME_HOST_ENV_H
#define SHIMMY_RUNTIME_HOST_ENV_H

#include <stdbool.h>

/** Reads one variable from the process environment. */
const char *shimmy_runtime_host_env_get(const char *name, void *userdata);

/** Writes one variable to the process environment. */
bool shimmy_runtime_host_env_set(const char *name, const char *value, void *userdata);

#endif
