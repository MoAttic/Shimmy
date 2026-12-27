/* SPDX-License-Identifier: MIT */
/* The process environment of the operating system. This file is the only one of the runtime that
 * tools/motech_guard.cfg lets read it. */
#include "host_env.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

/** Only whether the player set a value matters, so a short buffer is enough. */
enum { ENV_VALUE_BYTES = 256 };
#else
#include <stdlib.h>
#endif

const char *shimmy_runtime_host_env_get(const char *name, void *userdata)
{
    (void)userdata;
#if defined(_WIN32)
    /* A value longer than the buffer counts as set too. */
    static char val[ENV_VALUE_BYTES];
    DWORD n = GetEnvironmentVariableA(name, val, (DWORD)sizeof val);
    if (n == 0) {
        return NULL;
    }
    return n < sizeof val ? val : "set";
#else
    return getenv(name);
#endif
}

bool shimmy_runtime_host_env_set(const char *name, const char *value, void *userdata)
{
    (void)userdata;
#if defined(_WIN32)
    return SetEnvironmentVariableA(name, value) != 0;
#else
    /* The hints ask first, and an empty variable counts as not set. */
    return setenv(name, value, 1) == 0;
#endif
}
