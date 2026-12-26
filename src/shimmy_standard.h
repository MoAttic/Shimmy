/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_STANDARD_H
#define SHIMMY_STANDARD_H

/* The release standard of docs/ReleaseStandard.md, checked over a project folder. Every file is read
 * through shimmy_fs.h, so a unit test keeps the whole tree in memory. */

#include <stdbool.h>
#include <stddef.h>

/** Receives one broken rule as the path, the rule id and what is wrong. */
typedef void (*ShimmyStandardFn)(const char *path, const char *rule, const char *message, void *userdata);

/** Checks the project under root and reports each broken rule through report. Answers false when root
 * is no folder, a file cannot be read or memory runs out, and then the findings are not complete. */
bool shimmy_standard_check(const char *root, ShimmyStandardFn report, void *userdata, size_t *findings);

#endif
