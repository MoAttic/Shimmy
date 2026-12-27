/* SPDX-License-Identifier: MIT */
/* The host adapter of the library for the process environment. Every read goes through here. */
#ifndef SHIMMY_HOST_ENV_H
#define SHIMMY_HOST_ENV_H

/** Answers the value of one variable, or NULL when it is not set. */
const char *shimmy_host_env(const char *name);

#if !defined(_WIN32)
/** Answers the whole environment, to hand to a program that is started. */
char *const *shimmy_host_environ(void);
#endif

#endif
