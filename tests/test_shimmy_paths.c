/* SPDX-License-Identifier: MIT */
/* Standard and Portable path resolution. */
#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "shimmy/desktop.h"
#include "shimmy/paths.h"
#include "shimmy_fs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_failures;
static int g_checks;

static void check(int cond, const char *what)
{
    g_checks++;
    if (!cond) {
        g_failures++;
        fprintf(stderr, "FAIL: %s\n", what);
    }
}

static void check_str(const char *got, const char *want, const char *what)
{
    g_checks++;
    if (strcmp(got, want) != 0) {
        g_failures++;
        fprintf(stderr, "FAIL: %s\n  got:  %s\n  want: %s\n", what, got, want);
    }
}

static const ShimmyGameDescriptor k_desc = {.id = "example-game", .title = "Example Game", .version = "1.2.0"};

static void join(char *out, size_t cap, const char *a, const char *b)
{
    if (!shimmy_fs_join(out, cap, a, b)) {
        fprintf(stderr, "join overflow\n");
        exit(2);
    }
}

static void test_mode_detection(const char *scratch)
{
    char dir[1024];
    char marker[1024];
    join(dir, sizeof dir, scratch, "mode");
    shimmy_fs_remove_tree(dir, NULL, 0);
    check(shimmy_desktop_mkdir_p(dir, NULL, 0), "mode folder created");
    check(shimmy_paths_detect_mode(dir) == SHIMMY_INSTALL_STANDARD, "no marker is Standard");
    check(shimmy_paths_write_portable_marker(dir, NULL, 0), "portable marker written");
    check(shimmy_paths_detect_mode(dir) == SHIMMY_INSTALL_PORTABLE, "portable.txt is Portable");
    join(marker, sizeof marker, dir, SHIMMY_PORTABLE_MARKER);
    check(shimmy_fs_remove_file(marker), "marker removed");
    check(shimmy_desktop_mkdir_p(marker, NULL, 0), "marker folder created");
    check(shimmy_paths_detect_mode(dir) == SHIMMY_INSTALL_STANDARD, "a portable.txt folder is not a marker");
    check(shimmy_paths_detect_mode(NULL) == SHIMMY_INSTALL_STANDARD, "NULL folder is Standard");
    check(strcmp(shimmy_install_mode_name(SHIMMY_INSTALL_STANDARD), "Standard") == 0, "Standard name");
    check(strcmp(shimmy_install_mode_name(SHIMMY_INSTALL_PORTABLE), "Portable") == 0, "Portable name");
}

static void test_portable_resolution(const char *scratch)
{
    char dir[1024];
    char want[1024];
    char want_crash[1024];
    join(dir, sizeof dir, scratch, "Example Game Portable");
    shimmy_fs_remove_tree(dir, NULL, 0);
    check(shimmy_desktop_mkdir_p(dir, NULL, 0), "portable folder created");
    check(shimmy_paths_write_portable_marker(dir, NULL, 0), "portable marker written");

    /* Portable ignores every OS location, even when they are set. */
    ShimmyPathEnv env = {"/home/player", "/home/player/data", "/home/player/state", "C:\\Users\\player\\AppData\\Local"};
    ShimmyPaths p;
    char err[256];
    check(shimmy_paths_resolve_with(&k_desc, dir, &env, &p, err, sizeof err), "portable resolves");
    check(p.mode == SHIMMY_INSTALL_PORTABLE, "portable mode");
    check_str(p.install_dir, dir, "portable install folder");
    join(want, sizeof want, dir, "user");
    check_str(p.user_dir, want, "portable user folder is user/ beside the binary");
    join(want_crash, sizeof want_crash, want, "crashes");
    check_str(p.crash_dir, want_crash, "portable crash folder is user/crashes");

    ShimmyPathEnv empty;
    memset(&empty, 0, sizeof empty);
    check(shimmy_paths_resolve_with(&k_desc, dir, &empty, &p, err, sizeof err), "portable needs no OS location");
    check(shimmy_paths_ensure(&p, err, sizeof err), "portable folders created");
    check(shimmy_fs_is_dir(p.user_dir) && shimmy_fs_is_dir(p.crash_dir), "portable user and crash folders exist");

    /* A trailing separator is trimmed. */
    char slashed[1100];
    snprintf(slashed, sizeof slashed, "%s%s", dir, SHIMMY_SEP_STR);
    check(shimmy_paths_resolve_with(&k_desc, slashed, &env, &p, err, sizeof err), "slashed folder resolves");
    check_str(p.install_dir, dir, "trailing separator trimmed");
}

static void test_standard_resolution(const char *scratch)
{
    char dir[1024];
    join(dir, sizeof dir, scratch, "standard-install");
    shimmy_fs_remove_tree(dir, NULL, 0);
    check(shimmy_desktop_mkdir_p(dir, NULL, 0), "standard folder created");
    ShimmyPaths p;
    char err[256];

#if defined(_WIN32)
    ShimmyPathEnv env = {NULL, NULL, NULL, "C:\\Users\\player\\AppData\\Local\\"};
    check(shimmy_paths_resolve_with(&k_desc, dir, &env, &p, err, sizeof err), "standard resolves on Windows");
    check(p.mode == SHIMMY_INSTALL_STANDARD, "standard mode");
    check_str(p.user_dir, "C:\\Users\\player\\AppData\\Local\\example-game", "LOCALAPPDATA user folder");
    check_str(p.crash_dir, "C:\\Users\\player\\AppData\\Local\\example-game\\crashes", "LOCALAPPDATA crash folder");
    ShimmyPathEnv none = {NULL, NULL, NULL, NULL};
    check(!shimmy_paths_resolve_with(&k_desc, dir, &none, &p, err, sizeof err), "no LOCALAPPDATA is refused");
    check(strstr(err, "LOCALAPPDATA") != NULL, "refusal names LOCALAPPDATA");
#else
    ShimmyPathEnv env = {"/home/player", NULL, NULL, NULL};
    check(shimmy_paths_resolve_with(&k_desc, dir, &env, &p, err, sizeof err), "standard resolves from HOME");
    check(p.mode == SHIMMY_INSTALL_STANDARD, "standard mode");
    check_str(p.user_dir, "/home/player/.local/share/example-game", "HOME data folder");
    check_str(p.crash_dir, "/home/player/.local/state/example-game/crashes", "HOME state crash folder");

    ShimmyPathEnv xdg = {"/home/player", "/xdg/data/", "/xdg/state", NULL};
    check(shimmy_paths_resolve_with(&k_desc, dir, &xdg, &p, err, sizeof err), "standard resolves from XDG");
    check_str(p.user_dir, "/xdg/data/example-game", "XDG_DATA_HOME user folder");
    check_str(p.crash_dir, "/xdg/state/example-game/crashes", "XDG_STATE_HOME crash folder");

    ShimmyPathEnv relative = {"/home/player", "relative/data", "relative/state", NULL};
    check(shimmy_paths_resolve_with(&k_desc, dir, &relative, &p, err, sizeof err), "relative XDG resolves");
    check_str(p.user_dir, "/home/player/.local/share/example-game", "relative XDG_DATA_HOME is ignored");
    check_str(p.crash_dir, "/home/player/.local/state/example-game/crashes", "relative XDG_STATE_HOME is ignored");

    ShimmyPathEnv none = {NULL, NULL, NULL, NULL};
    check(!shimmy_paths_resolve_with(&k_desc, dir, &none, &p, err, sizeof err), "no HOME and no XDG is refused");
#endif
    check(!shimmy_paths_resolve_with(NULL, dir, &env, &p, err, sizeof err), "missing descriptor is refused");
    check(!shimmy_paths_resolve_with(&k_desc, "", &env, &p, err, sizeof err), "empty folder is refused");
}

static void test_binary_location(void)
{
    char path[1024];
    char dir[1024];
    check(shimmy_paths_binary_path(path, sizeof path), "binary path reads");
    check(shimmy_paths_binary_dir(dir, sizeof dir), "binary folder reads");
    check(strstr(path, "test_shimmy_paths") != NULL, "binary path names this test");
    check(strncmp(path, dir, strlen(dir)) == 0 && strlen(dir) < strlen(path), "binary folder holds the binary");
    char tiny[4];
    check(!shimmy_paths_binary_path(tiny, sizeof tiny), "tiny buffer is refused");
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: test_shimmy_paths <scratch folder>\n");
        return 2;
    }
    const char *scratch = argv[1];
    if (!shimmy_desktop_mkdir_p(scratch, NULL, 0)) {
        fprintf(stderr, "cannot create %s\n", scratch);
        return 2;
    }
    test_mode_detection(scratch);
    test_portable_resolution(scratch);
    test_standard_resolution(scratch);
    test_binary_location();
    printf("test_shimmy_paths: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
