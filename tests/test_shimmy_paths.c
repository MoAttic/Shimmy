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
    ShimmyPathEnv env = {"/players/player", "/players/player/data", "/players/player/state", "C:\\Users\\player\\AppData\\Local", NULL, NULL};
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
    ShimmyPathEnv env = {NULL, NULL, NULL, "C:\\Users\\player\\AppData\\Local\\", NULL, NULL};
    check(shimmy_paths_resolve_with(&k_desc, dir, &env, &p, err, sizeof err), "standard resolves on Windows");
    check(p.mode == SHIMMY_INSTALL_STANDARD, "standard mode");
    check_str(p.user_dir, "C:\\Users\\player\\AppData\\Local\\example-game", "LOCALAPPDATA user folder");
    check_str(p.crash_dir, "C:\\Users\\player\\AppData\\Local\\example-game\\crashes", "LOCALAPPDATA crash folder");
    ShimmyPathEnv none = {NULL, NULL, NULL, NULL, NULL, NULL};
    check(!shimmy_paths_resolve_with(&k_desc, dir, &none, &p, err, sizeof err), "no LOCALAPPDATA is refused");
    check(strstr(err, "LOCALAPPDATA") != NULL, "refusal names LOCALAPPDATA");
#else
    ShimmyPathEnv env = {"/players/player", NULL, NULL, NULL, NULL, NULL};
    check(shimmy_paths_resolve_with(&k_desc, dir, &env, &p, err, sizeof err), "standard resolves from HOME");
    check(p.mode == SHIMMY_INSTALL_STANDARD, "standard mode");
    check_str(p.user_dir, "/players/player/.local/share/example-game", "HOME data folder");
    check_str(p.crash_dir, "/players/player/.local/share/example-game/crashes", "HOME unified crash folder");

    ShimmyPathEnv xdg = {"/players/player", "/xdg/data/", "/xdg/state", NULL, NULL, NULL};
    check(shimmy_paths_resolve_with(&k_desc, dir, &xdg, &p, err, sizeof err), "standard resolves from XDG");
    check_str(p.user_dir, "/xdg/data/example-game", "XDG_DATA_HOME user folder");
    check_str(p.crash_dir, "/xdg/data/example-game/crashes", "XDG_DATA_HOME unified crash folder");

    ShimmyPathEnv relative = {"/players/player", "relative/data", "relative/state", NULL, NULL, NULL};
    check(shimmy_paths_resolve_with(&k_desc, dir, &relative, &p, err, sizeof err), "relative XDG resolves");
    check_str(p.user_dir, "/players/player/.local/share/example-game", "relative XDG_DATA_HOME is ignored");
    check_str(p.crash_dir, "/players/player/.local/share/example-game/crashes", "relative XDG crash folder falls back to HOME");

    ShimmyPathEnv none = {NULL, NULL, NULL, NULL, NULL, NULL};
    check(!shimmy_paths_resolve_with(&k_desc, dir, &none, &p, err, sizeof err), "no HOME and no XDG is refused");
#endif
    check(!shimmy_paths_resolve_with(NULL, dir, &env, &p, err, sizeof err), "missing descriptor is refused");
    check(!shimmy_paths_resolve_with(&k_desc, "", &env, &p, err, sizeof err), "empty folder is refused");
}

static void test_user_root_precedence(const char *scratch)
{
    char dir[1024];
    char want[1024];
    char want_crash[1024];
    char err[256];
    ShimmyPaths p;
    join(dir, sizeof dir, scratch, "precedence");
    shimmy_fs_remove_tree(dir, NULL, 0);
    check(shimmy_desktop_mkdir_p(dir, NULL, 0), "precedence folder created");

    ShimmyPathEnv env;
    memset(&env, 0, sizeof env);
    env.home = "/players/player";
    env.xdg_data_home = "/xdg/data";
    env.xdg_state_home = "/xdg/state";
    env.local_app_data = "C:\\Users\\player\\AppData\\Local";
    env.launcher_data = "/rl/data";

    /* Explicit user_dir beats the launcher folder, portable.txt and the OS folders. */
    check(shimmy_paths_write_portable_marker(dir, NULL, 0), "precedence marker written");
    check(shimmy_paths_resolve_user_with(&k_desc, dir, "/cli/user", &env, &p, err, sizeof err), "override resolves");
    check_str(p.user_dir, "/cli/user", "explicit user_dir wins first");
    join(want_crash, sizeof want_crash, "/cli/user", "crashes");
    check_str(p.crash_dir, want_crash, "override crash folder sits under the override");
    check(p.source == SHIMMY_USER_ROOT_OVERRIDE, "override source");

    /* Launcher folder beats portable.txt and the OS folders. */
    check(shimmy_paths_resolve_user_with(&k_desc, dir, NULL, &env, &p, err, sizeof err), "launcher resolves");
    check_str(p.user_dir, "/rl/data", "launcher data wins over portable.txt");
    join(want_crash, sizeof want_crash, "/rl/data", "crashes");
    check_str(p.crash_dir, want_crash, "launcher crash folder sits under the launcher folder");
    check(p.source == SHIMMY_USER_ROOT_LAUNCHER, "launcher source");

    /* An empty override falls through to the launcher folder. */
    check(shimmy_paths_resolve_user_with(&k_desc, dir, "", &env, &p, err, sizeof err), "empty override resolves");
    check_str(p.user_dir, "/rl/data", "empty override is ignored");

    /* Without a launcher folder portable.txt wins over the OS folders. */
    env.launcher_data = NULL;
    check(shimmy_paths_resolve_user_with(&k_desc, dir, NULL, &env, &p, err, sizeof err), "portable resolves");
    join(want, sizeof want, dir, "user");
    check_str(p.user_dir, want, "portable.txt wins over OS folders");
    check(p.source == SHIMMY_USER_ROOT_PORTABLE, "portable source");

    /* Without portable.txt the standard folders apply. */
    char plain[1024];
    join(plain, sizeof plain, scratch, "precedence-plain");
    shimmy_fs_remove_tree(plain, NULL, 0);
    check(shimmy_desktop_mkdir_p(plain, NULL, 0), "plain folder created");
#if !defined(_WIN32)
    check(shimmy_paths_resolve_user_with(&k_desc, plain, NULL, &env, &p, err, sizeof err), "standard resolves");
    check_str(p.user_dir, "/xdg/data/example-game", "standard folder is last");
    check(p.source == SHIMMY_USER_ROOT_STANDARD, "standard source");
#endif

    /* The plain resolver honors the launcher folder too. */
    env.launcher_data = "/rl/data";
    check(shimmy_paths_resolve_with(&k_desc, plain, &env, &p, err, sizeof err), "plain resolver resolves");
    check_str(p.user_dir, "/rl/data", "plain resolver honors the launcher folder");

    check(!shimmy_paths_resolve_user_with(NULL, dir, "/cli/user", &env, &p, err, sizeof err),
          "missing descriptor is refused with an override");
}

static void test_user_root_trailing_slashes(const char *scratch)
{
    char dir[1024];
    char err[256];
    ShimmyPaths p;
    join(dir, sizeof dir, scratch, "slashes");
    shimmy_fs_remove_tree(dir, NULL, 0);
    check(shimmy_desktop_mkdir_p(dir, NULL, 0), "slashes folder created");
    ShimmyPathEnv env;
    memset(&env, 0, sizeof env);
    env.home = "/players/player";

    env.launcher_data = "/rl/data///";
    check(shimmy_paths_resolve_user_with(&k_desc, dir, NULL, &env, &p, err, sizeof err), "slashed launcher resolves");
    check_str(p.user_dir, "/rl/data", "trailing slashes stripped from launcher data");

    env.launcher_data = "/rl/data/";
    check(shimmy_paths_resolve_user_with(&k_desc, dir, NULL, &env, &p, err, sizeof err), "one slash launcher resolves");
    check_str(p.user_dir, "/rl/data", "single trailing slash stripped from launcher data");

    env.launcher_data = "/";
    check(shimmy_paths_resolve_user_with(&k_desc, dir, NULL, &env, &p, err, sizeof err), "root launcher resolves");
    check_str(p.user_dir, "/", "a root launcher folder keeps its one slash");

    env.launcher_data = NULL;
    check(shimmy_paths_resolve_user_with(&k_desc, dir, "/cli/user//", &env, &p, err, sizeof err),
          "slashed override resolves");
    check_str(p.user_dir, "/cli/user", "trailing slashes stripped from the override");

    char big[SHIMMY_PATHS_MAX + 64];
    memset(big, 'a', sizeof big - 1);
    big[0] = '/';
    big[sizeof big - 1] = '\0';
    err[0] = '\0';
    check(!shimmy_paths_resolve_user_with(&k_desc, dir, big, &env, &p, err, sizeof err),
          "oversized override is refused");
    check(err[0] != '\0', "oversized override names a cause");
}

static void test_user_root_empty_and_unset(const char *scratch)
{
    char dir[1024];
    char err[256];
    ShimmyPaths p;
    join(dir, sizeof dir, scratch, "emptyenv");
    shimmy_fs_remove_tree(dir, NULL, 0);
    check(shimmy_desktop_mkdir_p(dir, NULL, 0), "emptyenv folder created");
    check(shimmy_paths_write_portable_marker(dir, NULL, 0), "emptyenv marker written");
    ShimmyPathEnv env;
    memset(&env, 0, sizeof env);
    env.home = "/players/player";

    env.launcher_data = "";
    check(shimmy_paths_resolve_user_with(&k_desc, dir, NULL, &env, &p, err, sizeof err), "empty launcher resolves");
    check(p.source == SHIMMY_USER_ROOT_PORTABLE, "empty launcher data is ignored");

    env.launcher_data = NULL;
    check(shimmy_paths_resolve_user_with(&k_desc, dir, NULL, &env, &p, err, sizeof err), "unset launcher resolves");
    check(p.source == SHIMMY_USER_ROOT_PORTABLE, "unset launcher data is ignored");

#if !defined(_WIN32)
    /* The process environment feeds the launcher folder too. */
    char saved[1024] = "";
    const char *old = getenv("RECOMPLAUNCHER_DATA");
    if (old)
        snprintf(saved, sizeof saved, "%s", old);
    setenv("RECOMPLAUNCHER_DATA", "", 1);
    shimmy_paths_env_current(&env);
    check(shimmy_paths_resolve_user_with(&k_desc, dir, NULL, &env, &p, err, sizeof err),
          "empty process variable resolves");
    check(p.source == SHIMMY_USER_ROOT_PORTABLE, "empty process variable is ignored");
    setenv("RECOMPLAUNCHER_DATA", "/rl/proc/", 1);
    shimmy_paths_env_current(&env);
    check(shimmy_paths_resolve_user_with(&k_desc, dir, NULL, &env, &p, err, sizeof err), "process variable resolves");
    check_str(p.user_dir, "/rl/proc", "process variable is read and stripped");
    unsetenv("RECOMPLAUNCHER_DATA");
    shimmy_paths_env_current(&env);
    check(env.launcher_data == NULL, "unset process variable reads as NULL");
    if (old)
        setenv("RECOMPLAUNCHER_DATA", saved, 1);
#endif
}

static void test_launcher_managed(void)
{
    check(shimmy_launcher_managed_value("1"), "RECOMPLAUNCHER=1 is managed");
    check(!shimmy_launcher_managed_value("0"), "RECOMPLAUNCHER=0 is not managed");
    check(!shimmy_launcher_managed_value(""), "empty RECOMPLAUNCHER is not managed");
    check(!shimmy_launcher_managed_value(NULL), "unset RECOMPLAUNCHER is not managed");
    ShimmyPathEnv env;
    memset(&env, 0, sizeof env);
    check(!shimmy_launcher_managed_with(&env), "empty environment is not managed");
    env.launcher = "1";
    check(shimmy_launcher_managed_with(&env), "environment with 1 is managed");
    env.launcher = "0";
    check(!shimmy_launcher_managed_with(&env), "environment with 0 is not managed");
    check(!shimmy_launcher_managed_with(NULL), "NULL environment is not managed");
#if !defined(_WIN32)
    char saved[64] = "";
    const char *old = getenv("RECOMPLAUNCHER");
    if (old)
        snprintf(saved, sizeof saved, "%.63s", old);
    setenv("RECOMPLAUNCHER", "1", 1);
    check(shimmy_launcher_managed(), "process RECOMPLAUNCHER=1 is managed");
    setenv("RECOMPLAUNCHER", "0", 1);
    check(!shimmy_launcher_managed(), "process RECOMPLAUNCHER=0 is not managed");
    setenv("RECOMPLAUNCHER", "", 1);
    check(!shimmy_launcher_managed(), "process empty RECOMPLAUNCHER is not managed");
    unsetenv("RECOMPLAUNCHER");
    check(!shimmy_launcher_managed(), "process unset RECOMPLAUNCHER is not managed");
    if (old)
        setenv("RECOMPLAUNCHER", saved, 1);
#endif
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
    test_user_root_precedence(scratch);
    test_user_root_trailing_slashes(scratch);
    test_user_root_empty_and_unset(scratch);
    test_launcher_managed();
    test_binary_location();
    printf("test_shimmy_paths: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
