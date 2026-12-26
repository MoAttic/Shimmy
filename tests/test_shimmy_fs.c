/* SPDX-License-Identifier: MIT */
/* The file helpers on the file system in memory that every other unit test uses. */

#include "fs_contract.h"
#include "memfs.h"

static int g_failures;
static int g_checks;

static void check(int cond, const char *what)
{
    g_checks++;
    if (!cond) {
        g_failures++;
        (void)fprintf(stderr, "FAIL: %s\n", what);
    }
}

static void test_null_paths(void)
{
    char text[8];
    check(!shimmy_fs_exists(NULL) && !shimmy_fs_is_dir(NULL), "NULL names nothing");
    check(shimmy_fs_make_dir(NULL) == EINVAL, "NULL is no folder to make");
    check(!shimmy_fs_remove_file(NULL) && !shimmy_fs_remove_empty_dir(NULL), "NULL removes nothing");
    check(shimmy_fs_read_text(NULL, text, sizeof text) == -1 && text[0] == '\0', "NULL reads nothing");
    char err[64];
    check(!shimmy_fs_write(NULL, "x", 1, err, sizeof err) && strcmp(err, "cannot write file: (none)") == 0,
          "NULL is no file to write");
}

static void test_link_circle(void)
{
    char a[1024];
    char b[1024];
    fs_contract_path(a, MEMFS_ROOT, "a");
    fs_contract_path(b, MEMFS_ROOT, "b");
    check(memfs_link(b, a) && memfs_link(a, b), "a circle of links is made");
    check(shimmy_fs_exists(a) && !shimmy_fs_is_dir(a), "a circle ends");
}

int main(void)
{
    memfs_start();
    fs_contract(MEMFS_ROOT, check, memfs_link);
    test_null_paths();
    test_link_circle();
    memfs_stop();
    printf("test_shimmy_fs: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
