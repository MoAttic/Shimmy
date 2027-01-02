/* SPDX-License-Identifier: MIT */
/* The checks of a built Windows program: the manifest and icon that cmake/ShimmyDesktopBundle.cmake puts into
 * it, and the hygiene a shipped release program must have. */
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

/** What a PE image carries beside its code, data and resources. */
typedef struct {
    size_t overlay;        /* bytes after the last section that are no signature */
    uint32_t symbols;      /* entries of the COFF symbol table */
    bool symbol_table;     /* the header names a symbol table */
    size_t debug_sections; /* sections named .debug* */
    size_t long_names;     /* sections whose name stands in the string table */
    size_t signature;      /* bytes of the Authenticode certificate table */
} ShimmyPeShape;

/** Measures an image. Answers what is wrong with its layout, or NULL. */
const char *shimmy_pe_measure(const uint8_t *data, size_t len, ShimmyPeShape *shape);

/** The release gate: no debug section, symbol table, long section name or byte after the last section, a
 * signature exactly when one is wanted, one manifest with the number 1 and an icon group with the number 1.
 * Answers what is wrong, or NULL. shape holds what was measured either way. */
const char *shimmy_pe_release(const uint8_t *data, size_t len, bool wants_signature, ShimmyPeShape *shape);

/** Reads a whole file into memory the caller frees. Answers false after saying why. */
typedef bool (*ShimmyPeRead)(const char *path, uint8_t **data, size_t *len);

/** Runs `<program.exe> <level> <version> [icon]` or `release <program.exe> unsigned|signed` and answers the exit
 * code. */
int shimmy_pe_check_cli(int argc, char **argv, ShimmyPeRead read_all);

#endif
