/* SPDX-License-Identifier: MIT */
/* shimmy_pack_run on the files of the operating system. */

#include "shimmy_pack_run.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

/** The mode of the bundle. */
enum { MODE_PROGRAM = 0755 };

static const unsigned PERMISSION_BITS = 0777u;

/** Looks at a path, links followed. */
static bool file_info(const char *path, ShimmyPackStat *out)
{
    struct stat st;
    if (stat(path, &st) != 0) {
        return false;
    }
    *out = (ShimmyPackStat){S_ISDIR(st.st_mode), S_ISREG(st.st_mode), (uint64_t)st.st_size,
                            (unsigned)(st.st_mode & PERMISSION_BITS)};
    return true;
}

/** Reads a whole file. */
static bool file_read(const char *path, uint8_t *out, size_t size)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        return false;
    }
    bool whole = size == 0 || fread(out, 1, size, f) == size;
    return fclose(f) == 0 && whole;
}

/** Lists the names of a folder. */
static bool file_list(const char *dir, ShimmyPackName each, void *ctx)
{
    DIR *d = opendir(dir);
    if (!d) {
        return false;
    }
    bool ok = true;
    for (struct dirent *e = readdir(d); ok && e; e = readdir(d)) {
        if (strcmp(e->d_name, ".") != 0 && strcmp(e->d_name, "..") != 0) {
            ok = each(ctx, e->d_name);
        }
    }
    return closedir(d) == 0 && ok;
}

/** Removes a bundle that was not written whole. */
static bool discard(const char *path, int cause)
{
    if (remove(path) != 0) {
        (void)fprintf(stderr, "shimmy_pack_run: cannot remove '%s': %s\n", path, strerror(errno));
    }
    errno = cause;
    return false;
}

/** Writes a program file. */
static bool file_write_program(const char *path, const uint8_t *data, size_t len)
{
    FILE *out = fopen(path, "wb");
    if (!out) {
        return false;
    }
    bool ok = fwrite(data, 1, len, out) == len && !ferror(out);
    if (fclose(out) != 0 || !ok) {
        return discard(path, errno);
    }
    return chmod(path, MODE_PROGRAM) == 0 || discard(path, errno);
}

/** Packs a bundle on the real files. */
int main(int argc, char **argv)
{
    static const ShimmyPackFiles files = {file_info, file_read, file_list, file_write_program};
    return shimmy_pack_run(argc, argv, &files);
}
