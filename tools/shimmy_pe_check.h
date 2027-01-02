/* SPDX-License-Identifier: MIT */
/* The check of the manifest and icon that cmake/ShimmyDesktopBundle.cmake puts into a Windows program. */
#ifndef SHIMMY_PE_CHECK_H
#define SHIMMY_PE_CHECK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** What a Windows program must carry. */
typedef struct {
    const char *level;   /* asInvoker or requireAdministrator */
    const char *version; /* the four part version of its assemblyIdentity */
    bool icon;           /* an icon group with the number 1 */
} ShimmyPeWanted;

/** Reads a 32 or 64 bit PE image and answers what is wrong with it, or NULL when it holds all that is wanted.
 * An image cut short or damaged is refused and never read past its end. */
const char *shimmy_pe_check(const uint8_t *data, size_t len, const ShimmyPeWanted *wanted);

/** Reads a whole file into memory the caller frees. Answers false after saying why. */
typedef bool (*ShimmyPeRead)(const char *path, uint8_t **data, size_t *len);

/** Runs `<program.exe> <level> <version> [icon]` and answers the exit code. */
int shimmy_pe_check_cli(int argc, char **argv, ShimmyPeRead read_all);

#endif
