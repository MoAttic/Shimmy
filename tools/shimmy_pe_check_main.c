/* SPDX-License-Identifier: MIT */
/* Checks a built Windows program:
 *   shimmy_pe_check <program.exe> asInvoker|requireAdministrator <a.b.c.d> [icon]
 *   shimmy_pe_check release <program.exe> unsigned|signed
 * cmake/ShimmyDesktopBundle.cmake runs the first after the link. The Windows packaging of
 * cmake/ShimmyWindowsPackage.cmake and cmake/ShimmyPortableArchive.cmake runs the release gate. */

#include "shimmy_pe_check.h"

#include <stdio.h>
#include <stdlib.h>

/** Reads the size of an open file and goes back to its start. */
static bool file_size(FILE *f, size_t *size)
{
    if (fseek(f, 0, SEEK_END) != 0) {
        return false;
    }
    int64_t end = ftell(f);
    *size = end > 0 ? (size_t)end : 0;
    return end > 0 && fseek(f, 0, SEEK_SET) == 0;
}

/** Reads a whole file into memory the caller frees. */
static bool read_all(const char *path, uint8_t **data, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        (void)fprintf(stderr, "shimmy_pe_check: cannot open '%s'\n", path);
        return false;
    }
    *data = file_size(f, len) ? (uint8_t *)malloc(*len) : NULL;
    bool whole = *data && fread(*data, 1, *len, f) == *len;
    whole = fclose(f) == 0 && whole;
    if (!whole) {
        (void)fprintf(stderr, "shimmy_pe_check: cannot read '%s'\n", path);
        free(*data);
        *data = NULL;
    }
    return whole;
}

/** Checks one program. */
int main(int argc, char **argv)
{
    return shimmy_pe_check_cli(argc, argv, read_all);
}
