/* SPDX-License-Identifier: MIT */
/* The process environment of the operating system. This file is the only one of the library that
 * tools/motech_guard.cfg lets read it. */
#include "shimmy_host_env.h"

#include <stdlib.h>
#if !defined(_WIN32)
#include <unistd.h>
#endif

const char *shimmy_host_env(const char *name)
{
    return getenv(name);
}

#if !defined(_WIN32)
char *const *shimmy_host_environ(void)
{
    return environ;
}
#endif
