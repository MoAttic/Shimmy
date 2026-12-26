/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_TEST_FS_CONTRACT_H
#define SHIMMY_TEST_FS_CONTRACT_H

/* What the library expects of a file system. The unit test runs these checks on the file system in
 * memory and the integration test on a real folder, so the two cannot drift apart. */

#include "shimmy_fs.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef void (*FsContractCheck)(int ok, const char *what);
typedef bool (*FsContractLink)(const char *target, const char *path);

typedef struct {
    int files;
    int dirs;
    int stop_after; /* 0 lists everything. */
} FsContractCount;

static bool fs_contract_count(const char *name, bool is_dir, void *userdata)
{
    FsContractCount *c = (FsContractCount *)userdata;
    if (name[0] == '.') {
        return false;
    }
    if (is_dir) {
        c->dirs++;
    } else {
        c->files++;
    }
    return c->stop_after == 0 || c->files + c->dirs < c->stop_after;
}

static void fs_contract_path(char out[1024], const char *root, const char *leaf)
{
    if (!shimmy_fs_join(out, 1024, root, leaf)) {
        (void)fprintf(stderr, "contract path too long\n");
        exit(2);
    }
}

/* root is a folder that exists and is empty. Without link the link checks do not run. */
static void fs_contract(const char *root, FsContractCheck check, FsContractLink link)
{
    char dir[1024];
    char file[1024];
    char other[1024];
    char missing[1024];
    char below[1024];
    char text[32];
    fs_contract_path(dir, root, "dir");
    fs_contract_path(file, dir, "file");
    fs_contract_path(other, dir, "other");
    fs_contract_path(missing, root, "missing");
    fs_contract_path(below, missing, "below");

    check(shimmy_fs_make_dir(dir) == 0 && shimmy_fs_is_dir(dir), "a folder is made");
    check(shimmy_fs_make_dir(dir) == 0, "a folder that is there is no error");
    check(shimmy_fs_make_dir(below) == ENOENT, "a folder needs its parent");
    check(!shimmy_fs_write(below, "x", 1, NULL, 0), "a file needs its folder");
    check(!shimmy_fs_write(dir, "x", 1, NULL, 0), "a folder is no file to write");

    check(shimmy_fs_write(file, "0123456789", 10, NULL, 0), "a file is written");
    check(shimmy_fs_exists(file) && !shimmy_fs_is_dir(file), "it is there and no folder");
    check(shimmy_fs_make_dir(file) == ENOTDIR, "a file in the place of a folder is refused");
    check(shimmy_fs_read_text(file, text, sizeof text) == 10 && strcmp(text, "0123456789") == 0, "it reads back");
    check(shimmy_fs_read_text(file, text, 5) == 4 && strcmp(text, "0123") == 0, "a small buffer takes the first bytes");
    check(shimmy_fs_read_tail(file, text, 5) == 4 && strcmp(text, "6789") == 0, "the tail takes the last bytes");
    check(shimmy_fs_read_tail(file, text, sizeof text) == 10, "the tail of a short file is the whole file");
    check(shimmy_fs_read_text(missing, text, sizeof text) == -1 && text[0] == '\0', "a missing file reads -1");
    check(shimmy_fs_read_text(dir, text, sizeof text) < 0, "reading a folder as text fails");
    check(shimmy_fs_read_tail(dir, text, sizeof text) < 0, "reading the tail of a folder fails");

    uint8_t *all = NULL;
    size_t size = 0;
    check(shimmy_fs_read_all(file, 10, &all, &size) && size == 10 && memcmp(all, "0123456789", 10) == 0,
          "a whole file reads");
    free(all);
    check(!shimmy_fs_read_all(file, 9, &all, &size) && !all && size == 0, "a file over the limit is refused");
    check(!shimmy_fs_read_all(missing, 9, &all, &size) && !all, "a missing file is refused");
    check(shimmy_fs_write(other, "", 0, NULL, 0) && shimmy_fs_exists(other), "an empty file is written");
    check(!shimmy_fs_read_all(other, 9, &all, &size) && !all, "an empty file is refused");

    check(shimmy_fs_rename(file, other), "a file moves over another");
    check(!shimmy_fs_exists(file) && shimmy_fs_read_text(other, text, sizeof text) == 10, "the new name has the bytes");
    check(!shimmy_fs_rename(missing, file), "a missing file does not move");
    check(!shimmy_fs_rename(other, below), "a file does not move below a missing folder");

    char sub[1024];
    char deep[1024];
    fs_contract_path(sub, dir, "sub");
    fs_contract_path(deep, sub, "deep");
    check(shimmy_fs_make_dir(sub) == 0 && shimmy_fs_write(deep, "d", 1, NULL, 0), "a folder holds a file");
    FsContractCount seen = {0, 0, 0};
    check(shimmy_fs_list(dir, fs_contract_count, &seen) && seen.files == 1 && seen.dirs == 1,
          "a listing names what is right inside");
    FsContractCount one = {0, 0, 1};
    check(shimmy_fs_list(dir, fs_contract_count, &one) && one.files + one.dirs == 1, "a callback stops the listing");
    FsContractCount none = {0, 0, 0};
    check(shimmy_fs_list(missing, fs_contract_count, &none) && none.files + none.dirs == 0,
          "a missing folder lists nothing");
#if !defined(_WIN32)
    check(!shimmy_fs_list(other, fs_contract_count, &none), "a file is no folder to list");
#endif

    check(!shimmy_fs_remove_empty_dir(dir), "a folder with files stays");
    check(!shimmy_fs_remove_file(dir) && shimmy_fs_is_dir(dir), "a folder is not removed as a file");
    check(shimmy_fs_remove_file(missing) && shimmy_fs_remove_empty_dir(missing), "what is missing is gone");
    char moved[1024];
    char moved_deep[1024];
    fs_contract_path(moved, root, "moved");
    fs_contract_path(moved_deep, moved, "deep");
    check(shimmy_fs_rename(sub, moved) && shimmy_fs_exists(moved_deep) && !shimmy_fs_exists(sub),
          "a folder moves with its files");

    if (link) {
        char to_dir[1024];
        char through[1024];
        char dangling[1024];
        fs_contract_path(to_dir, dir, "to-moved");
        fs_contract_path(through, to_dir, "deep");
        fs_contract_path(dangling, dir, "dangling");
        check(link(moved, to_dir) && link(missing, dangling), "links are made");
        check(shimmy_fs_is_dir(to_dir) && shimmy_fs_exists(through), "a link to a folder leads inside");
        check(shimmy_fs_exists(dangling) && !shimmy_fs_is_dir(dangling), "a dangling link exists");
        check(shimmy_fs_read_text(dangling, text, sizeof text) == -1, "a dangling link reads nothing");
        FsContractCount linked = {0, 0, 0};
        check(shimmy_fs_list(dir, fs_contract_count, &linked) && linked.files == 3 && linked.dirs == 0,
              "a link is listed as no folder");
        check(shimmy_fs_remove_tree(to_dir, NULL, 0) && !shimmy_fs_exists(to_dir) && shimmy_fs_exists(moved_deep),
              "a tree removal of a link removes only the link");
        check(link(moved, to_dir), "the link is back");
    }
    check(shimmy_fs_remove_tree(dir, NULL, 0) && !shimmy_fs_exists(dir), "a tree is removed");
    check(shimmy_fs_exists(moved_deep), "a tree removal follows no link");
    check(shimmy_fs_remove_tree(moved, NULL, 0) && !shimmy_fs_exists(moved), "the moved folder is removed");
}

#endif
