/* SPDX-License-Identifier: MIT */
/* Uninstaller plans and execution for Standard and Portable installs, Keep User Data and Remove
 * Everything, the folder refusals and the command line. Every file lives under the scratch folder. */
#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "shimmy/desktop.h"
#include "shimmy/paths.h"
#include "shimmy/uninstall.h"
#include "shimmy_fs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <direct.h>
static int change_dir(const char *dir)
{
    return _chdir(dir);
}
#else
#include <unistd.h>
static int change_dir(const char *dir)
{
    return chdir(dir);
}
#endif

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

static const char *const k_preserved[] = {"saves", "mods", "settings.ini", "memcards/slot1"};

static const ShimmyGameDescriptor k_desc = {
    .id = "shimmy-test-uninstall-game",
    .title = "Uninstall Test Game",
    .version = "1.2.0",
    .executable_name = "uninstall_test_game",
    .preserved_user_paths = k_preserved,
    .preserved_user_path_count = 4,
};

static void join(char *out, size_t cap, const char *a, const char *b)
{
    if (!shimmy_fs_join(out, cap, a, b)) {
        fprintf(stderr, "join overflow\n");
        exit(2);
    }
}

static void put(const char *dir, const char *rel, const char *text)
{
    char path[1024];
    char parent[1024];
    join(path, sizeof path, dir, rel);
    snprintf(parent, sizeof parent, "%s", path);
    char *slash = strrchr(parent, SHIMMY_SEP);
    char *fwd = strrchr(parent, '/');
    if (fwd && (!slash || fwd > slash))
        slash = fwd;
    if (slash)
        *slash = '\0';
    if (!shimmy_desktop_mkdir_p(parent, NULL, 0) || !shimmy_fs_write(path, text, strlen(text), NULL, 0)) {
        fprintf(stderr, "cannot write %s\n", path);
        exit(2);
    }
}

static bool has(const char *dir, const char *rel)
{
    char path[1024];
    join(path, sizeof path, dir, rel);
    return shimmy_fs_exists(path);
}

static const char *binary_name(void)
{
#if defined(_WIN32)
    return "uninstall_test_game.exe";
#else
    return "uninstall_test_game";
#endif
}

static void fill_install(const char *install)
{
    put(install, binary_name(), "binary");
    put(install, "version.txt", "1.2.0\n");
    put(install, "data/assets.bin", "assets");
    put(install, "data/deep/more.bin", "more");
    put(install, "saves/slot1.sav", "save");
    put(install, "mods/m.txt", "mod");
    put(install, "settings.ini", "x=1");
    put(install, "memcards/slot1/card.mcd", "card");
    put(install, "memcards/slot2/card.mcd", "card2");
}

typedef struct {
    char root[1024];
    char home[1024];
    char data_base[1024];
    char install[1024];
    char crash[1024];
    char state_game[1024];
    char desktop[1024];
    char programs[1024];
    char local[1024];
    ShimmyUninstallEnv env;
    ShimmyPaths paths;
} Standard;

/* Builds a Standard install the way the wizard lays it out on this OS. */
static void build_standard(Standard *s, const char *scratch)
{
    memset(s, 0, sizeof *s);
    join(s->root, sizeof s->root, scratch, "standard");
    shimmy_fs_remove_tree(s->root, NULL, 0);
#if defined(_WIN32)
    join(s->local, sizeof s->local, s->root, "LocalAppData");
    char programs_base[1024];
    join(programs_base, sizeof programs_base, s->local, "Programs");
    join(s->install, sizeof s->install, programs_base, k_desc.id);
    join(s->desktop, sizeof s->desktop, s->root, "Desktop");
    join(s->programs, sizeof s->programs, s->root, "StartMenuPrograms");
    s->env.path_env.local_app_data = s->local;
    s->env.windows_desktop_dir = s->desktop;
    s->env.windows_programs_dir = s->programs;
#else
    join(s->home, sizeof s->home, s->root, "home");
    join(s->data_base, sizeof s->data_base, s->home, ".local/share");
    join(s->install, sizeof s->install, s->data_base, k_desc.id);
    s->env.path_env.home = s->home;
#endif
    fill_install(s->install);
    char err[256];
    if (!shimmy_paths_resolve_with(&k_desc, s->install, &s->env.path_env, &s->paths, err, sizeof err)) {
        fprintf(stderr, "resolve failed: %s\n", err);
        exit(2);
    }
    snprintf(s->crash, sizeof s->crash, "%s", s->paths.crash_dir);
    put(s->crash, "20261216-000000-1/report.txt", "report");
#if defined(_WIN32)
    put(s->paths.user_dir, "profile.dat", "profile");
    char lnk[300];
    snprintf(lnk, sizeof lnk, "%s.lnk", k_desc.title);
    put(s->desktop, lnk, "lnk");
    put(s->programs, lnk, "lnk");
#else
    char rel[300];
    snprintf(rel, sizeof rel, "applications/%s.desktop", k_desc.id);
    put(s->data_base, rel, "[Desktop Entry]");
    snprintf(rel, sizeof rel, "icons/hicolor/256x256/apps/%s.png", k_desc.id);
    put(s->data_base, rel, "png");
    snprintf(rel, sizeof rel, "Desktop/%s.desktop", k_desc.id);
    put(s->home, rel, "[Desktop Entry]");
    char state[1024];
    join(state, sizeof state, s->home, ".local/state");
    join(s->state_game, sizeof s->state_game, state, k_desc.id);
    put(s->state_game, "other-state.txt", "kept by keep, removed by everything");
#endif
}

static size_t count_action(const ShimmyUninstallPlan *p, ShimmyUninstallAction a, ShimmyUninstallItemKind k)
{
    size_t n = 0;
    for (size_t i = 0; i < p->item_count; ++i)
        if (p->items[i].action == a && p->items[i].kind == k)
            n++;
    return n;
}

static void test_standard_keep(const char *scratch)
{
    Standard s;
    build_standard(&s, scratch);
    ShimmyUninstallPlan *plan = (ShimmyUninstallPlan *)malloc(sizeof *plan);
    char err[512];
    check(shimmy_uninstall_plan(&k_desc, &s.paths, SHIMMY_UNINSTALL_KEEP_USER_DATA, &s.env, plan, err, sizeof err),
          "standard keep plan builds");
    check(plan->paths.mode == SHIMMY_INSTALL_STANDARD, "the plan is Standard");
    check(count_action(plan, SHIMMY_UNINSTALL_REMOVE_TREE_KEEP, SHIMMY_UNINSTALL_ITEM_INSTALL) == 1,
          "the install folder is removed except preserved paths");
    check(count_action(plan, SHIMMY_UNINSTALL_KEEP, SHIMMY_UNINSTALL_ITEM_PRESERVED) == 4, "four preserved paths kept");
    check(count_action(plan, SHIMMY_UNINSTALL_REMOVE_FILE, SHIMMY_UNINSTALL_ITEM_SHORTCUT) == 2, "two shortcuts removed");
    check(count_action(plan, SHIMMY_UNINSTALL_KEEP, SHIMMY_UNINSTALL_ITEM_CRASH_REPORTS) +
                  count_action(plan, SHIMMY_UNINSTALL_KEEP, SHIMMY_UNINSTALL_ITEM_USER_DATA) >=
              1,
          "user data or crash reports are listed as kept");
    char text[8192];
    check(shimmy_uninstall_format_plan(plan, text, sizeof text) > 0, "plan formats");
    check(strstr(text, "Remove  game files") != NULL && strstr(text, "Keep    user data") != NULL,
          "plan text lists removals and keeps");

    ShimmyUninstallResult r;
    check(shimmy_uninstall_execute(plan, &r), "standard keep executes");
    check(r.failed == 0 && r.removed > 0 && r.kept > 0, "standard keep counts");
    check(!has(s.install, binary_name()) && !has(s.install, "version.txt") && !has(s.install, "data"),
          "game files are gone");
    check(has(s.install, "saves/slot1.sav") && has(s.install, "mods/m.txt") && has(s.install, "settings.ini"),
          "saves, mods and settings stay");
    check(has(s.install, "memcards/slot1/card.mcd") && !has(s.install, "memcards/slot2"),
          "a nested preserved path stays and its sibling goes");
    check(shimmy_fs_exists(s.crash), "crash reports stay");
#if defined(_WIN32)
    check(has(s.paths.user_dir, "profile.dat"), "the per-user data folder stays");
    char lnk[300];
    snprintf(lnk, sizeof lnk, "%s.lnk", k_desc.title);
    check(!has(s.desktop, lnk) && !has(s.programs, lnk), "both shortcuts are gone");
#else
    char rel[300];
    snprintf(rel, sizeof rel, "applications/%s.desktop", k_desc.id);
    check(!has(s.data_base, rel), "the menu entry is gone");
    snprintf(rel, sizeof rel, "Desktop/%s.desktop", k_desc.id);
    check(!has(s.home, rel), "the Desktop entry is gone");
    snprintf(rel, sizeof rel, "icons/hicolor/256x256/apps/%s.png", k_desc.id);
    check(!has(s.data_base, rel), "the menu icon is gone");
    check(has(s.state_game, "other-state.txt"), "other state stays");
#endif
    free(plan);
}

static void test_standard_everything(const char *scratch)
{
    Standard s;
    build_standard(&s, scratch);
    ShimmyUninstallPlan *plan = (ShimmyUninstallPlan *)malloc(sizeof *plan);
    char err[512];
    check(shimmy_uninstall_plan(&k_desc, &s.paths, SHIMMY_UNINSTALL_REMOVE_EVERYTHING, &s.env, plan, err, sizeof err),
          "standard remove everything plan builds");
    check(count_action(plan, SHIMMY_UNINSTALL_REMOVE_TREE, SHIMMY_UNINSTALL_ITEM_INSTALL) == 1,
          "the whole install folder is removed");
    check(count_action(plan, SHIMMY_UNINSTALL_KEEP, SHIMMY_UNINSTALL_ITEM_PRESERVED) == 0, "nothing is kept");
    ShimmyUninstallResult r;
    check(shimmy_uninstall_execute(plan, &r), "standard remove everything executes");
    check(!shimmy_fs_exists(s.install), "the install folder is gone");
    check(!shimmy_fs_exists(s.crash), "crash reports are gone");
#if defined(_WIN32)
    check(!shimmy_fs_exists(s.paths.user_dir), "the per-user data folder is gone");
#else
    check(shimmy_fs_exists(s.state_game), "an unrelated legacy state folder is not touched");
    check(shimmy_fs_exists(s.data_base), "the data base folder stays");
    check(shimmy_fs_exists(s.home), "home stays");
#endif
    free(plan);
}

static void build_portable(char *dir, size_t cap, const char *scratch, char *outside, size_t outside_cap)
{
    char parent[1024];
    join(parent, sizeof parent, scratch, "portable-parent");
    shimmy_fs_remove_tree(parent, NULL, 0);
    join(dir, cap, parent, "Uninstall Test Game");
    fill_install(dir);
    check(shimmy_paths_write_portable_marker(dir, NULL, 0), "portable marker written");
    put(dir, "user/settings.cfg", "cfg");
    put(dir, "user/crashes/20261216-000000-1/report.txt", "report");
    join(outside, outside_cap, parent, "sibling.txt");
    put(parent, "sibling.txt", "keep me");
}

static void test_portable(const char *scratch)
{
    char dir[1024];
    char outside[1024];
    build_portable(dir, sizeof dir, scratch, outside, sizeof outside);
    /* Portable must never read or touch OS locations, even when they hold this game's files. */
    char fake_home[1024];
    join(fake_home, sizeof fake_home, scratch, "portable-home");
    shimmy_fs_remove_tree(fake_home, NULL, 0);
    char desktop_rel[300];
    snprintf(desktop_rel, sizeof desktop_rel, "Desktop/%s.desktop", k_desc.id);
    put(fake_home, desktop_rel, "[Desktop Entry]");
    ShimmyUninstallEnv env;
    memset(&env, 0, sizeof env);
    env.path_env.home = fake_home;
    env.path_env.local_app_data = fake_home;
    env.windows_desktop_dir = fake_home;
    env.windows_programs_dir = fake_home;

    ShimmyPaths paths;
    char err[512];
    check(shimmy_paths_resolve_with(&k_desc, dir, &env.path_env, &paths, err, sizeof err), "portable resolves");
    check(paths.mode == SHIMMY_INSTALL_PORTABLE, "the install is Portable");
    ShimmyUninstallPlan *plan = (ShimmyUninstallPlan *)malloc(sizeof *plan);
    check(shimmy_uninstall_plan(&k_desc, &paths, SHIMMY_UNINSTALL_KEEP_USER_DATA, &env, plan, err, sizeof err),
          "portable keep plan builds");
    check(count_action(plan, SHIMMY_UNINSTALL_REMOVE_FILE, SHIMMY_UNINSTALL_ITEM_SHORTCUT) == 0,
          "portable plans touch no shortcut");
    check(count_action(plan, SHIMMY_UNINSTALL_KEEP, SHIMMY_UNINSTALL_ITEM_PRESERVED) == 5,
          "portable keeps user/ and the preserved paths");
    ShimmyUninstallResult r;
    check(shimmy_uninstall_execute(plan, &r), "portable keep executes");
    check(!has(dir, binary_name()) && !has(dir, SHIMMY_PORTABLE_MARKER) && !has(dir, "data"),
          "portable game files and marker are gone");
    check(has(dir, "user/settings.cfg") && has(dir, "user/crashes"), "the user folder stays");
    check(has(dir, "saves/slot1.sav"), "portable saves stay");
    check(shimmy_fs_exists(outside), "a file beside the portable folder stays");
    check(has(fake_home, desktop_rel), "an OS shortcut with the same id stays");

    build_portable(dir, sizeof dir, scratch, outside, sizeof outside);
    check(shimmy_paths_resolve_with(&k_desc, dir, &env.path_env, &paths, err, sizeof err), "portable resolves again");
    check(shimmy_uninstall_plan(&k_desc, &paths, SHIMMY_UNINSTALL_REMOVE_EVERYTHING, &env, plan, err, sizeof err),
          "portable remove everything plan builds");
    check(shimmy_uninstall_execute(plan, &r), "portable remove everything executes");
    check(!shimmy_fs_exists(dir), "the portable folder is gone");
    check(shimmy_fs_exists(outside), "the sibling file still stays");
    check(has(fake_home, desktop_rel), "the OS shortcut still stays");
    free(plan);
}

static void test_refusals(const char *scratch)
{
    ShimmyUninstallEnv env;
    memset(&env, 0, sizeof env);
    ShimmyPaths paths;
    memset(&paths, 0, sizeof paths);
    ShimmyUninstallPlan *plan = (ShimmyUninstallPlan *)malloc(sizeof *plan);
    char err[512];

#if defined(_WIN32)
    snprintf(paths.install_dir, sizeof paths.install_dir, "C:\\");
#else
    snprintf(paths.install_dir, sizeof paths.install_dir, "/");
#endif
    check(!shimmy_uninstall_plan(&k_desc, &paths, SHIMMY_UNINSTALL_REMOVE_EVERYTHING, &env, plan, err, sizeof err),
          "a root is refused");
    snprintf(paths.install_dir, sizeof paths.install_dir, "relative/game");
    check(!shimmy_uninstall_plan(&k_desc, &paths, SHIMMY_UNINSTALL_REMOVE_EVERYTHING, &env, plan, err, sizeof err),
          "a relative folder is refused");

    char unmarked[1024];
    join(unmarked, sizeof unmarked, scratch, "unmarked");
    shimmy_fs_remove_tree(unmarked, NULL, 0);
    put(unmarked, "holiday-photos/1.jpg", "jpg");
    snprintf(paths.install_dir, sizeof paths.install_dir, "%s", unmarked);
    check(!shimmy_uninstall_plan(&k_desc, &paths, SHIMMY_UNINSTALL_REMOVE_EVERYTHING, &env, plan, err, sizeof err),
          "a folder with no game marker is refused");
    check(strstr(err, "not a game install") != NULL, "the refusal says why");
    check(has(unmarked, "holiday-photos/1.jpg"), "a refused folder is untouched");

#if !defined(_WIN32)
    char home[1024];
    join(home, sizeof home, scratch, "refuse-home");
    put(home, "version.txt", "1.0.0");
    env.path_env.home = home;
    snprintf(paths.install_dir, sizeof paths.install_dir, "%s", home);
    check(!shimmy_uninstall_plan(&k_desc, &paths, SHIMMY_UNINSTALL_REMOVE_EVERYTHING, &env, plan, err, sizeof err),
          "the home folder is refused even with a version.txt");
    char data_base[1024];
    join(data_base, sizeof data_base, home, ".local/share");
    put(data_base, "version.txt", "1.0.0");
    snprintf(paths.install_dir, sizeof paths.install_dir, "%s", data_base);
    check(!shimmy_uninstall_plan(&k_desc, &paths, SHIMMY_UNINSTALL_REMOVE_EVERYTHING, &env, plan, err, sizeof err),
          "the data base folder is refused");
#endif
    check(!shimmy_uninstall_plan(NULL, &paths, SHIMMY_UNINSTALL_REMOVE_EVERYTHING, &env, plan, err, sizeof err),
          "a missing descriptor is refused");
    free(plan);
}

#if !defined(_WIN32)
static bool count_entry(const char *name, bool is_dir, void *userdata)
{
    (void)name;
    (void)is_dir;
    ++*(int *)userdata;
    return true;
}

/* A tree removal that is given a link removes the link. A listing says when it could not read. */
static void test_fs_links_and_lists(const char *scratch)
{
    char target[1024];
    char link[1024];
    join(target, sizeof target, scratch, "root-link-target");
    join(link, sizeof link, scratch, "root-link");
    shimmy_fs_remove_tree(target, NULL, 0);
    shimmy_fs_remove_tree(link, NULL, 0);
    put(target, "precious.txt", "never delete");
    check(symlink(target, link) == 0, "root link created");
    check(shimmy_fs_remove_tree(link, NULL, 0), "a linked root is removed");
    check(!shimmy_fs_exists(link) && has(target, "precious.txt"), "only the link is gone");

    int seen = 0;
    char missing[1024];
    join(missing, sizeof missing, scratch, "no-such-folder");
    check(shimmy_fs_list(missing, count_entry, &seen) && seen == 0, "a missing folder lists nothing");
    char file[1024];
    join(file, sizeof file, target, "precious.txt");
    check(!shimmy_fs_list(file, count_entry, &seen), "a file is no folder to list");
    char text[64];
    check(shimmy_fs_read_text(target, text, sizeof text) < 0, "reading a folder as text fails");
    check(shimmy_fs_read_tail(target, text, sizeof text) < 0, "reading the tail of a folder fails");
}

static void test_symlink_safety(const char *scratch)
{
    char dir[1024];
    char outside[1024];
    join(dir, sizeof dir, scratch, "symlink-install");
    join(outside, sizeof outside, scratch, "symlink-target");
    shimmy_fs_remove_tree(dir, NULL, 0);
    shimmy_fs_remove_tree(outside, NULL, 0);
    fill_install(dir);
    put(outside, "precious.txt", "never delete");
    char link[1024];
    join(link, sizeof link, dir, "linked-folder");
    check(symlink(outside, link) == 0, "symlink created");
    char home[1024];
    join(home, sizeof home, scratch, "symlink-home");
    ShimmyUninstallEnv env;
    memset(&env, 0, sizeof env);
    env.path_env.home = home;
    ShimmyPaths paths;
    char err[512];
    check(shimmy_paths_resolve_with(&k_desc, dir, &env.path_env, &paths, err, sizeof err), "symlink install resolves");
    ShimmyUninstallPlan *plan = (ShimmyUninstallPlan *)malloc(sizeof *plan);
    check(shimmy_uninstall_plan(&k_desc, &paths, SHIMMY_UNINSTALL_REMOVE_EVERYTHING, &env, plan, err, sizeof err),
          "symlink plan builds");
    ShimmyUninstallResult r;
    check(shimmy_uninstall_execute(plan, &r), "symlink plan executes");
    check(!shimmy_fs_exists(dir), "the install folder and its link are gone");
    check(has(outside, "precious.txt"), "the link target is never followed");
    free(plan);
}
#endif

/* A user data path the plan cannot keep must stop the uninstall, never be dropped from the list. */
static void test_unkeepable_paths(const char *scratch)
{
    char dir[1024];
    join(dir, sizeof dir, scratch, "unkeepable");
    shimmy_fs_remove_tree(dir, NULL, 0);
    put(dir, "version.txt", "1.2.0");
    put(dir, "saves/a.sav", "save");
    char home[1024];
    join(home, sizeof home, scratch, "unkeepable-home");
    ShimmyUninstallEnv env;
    memset(&env, 0, sizeof env);
#if defined(_WIN32)
    env.path_env.local_app_data = home;
    env.windows_desktop_dir = home;
    env.windows_programs_dir = home;
#else
    env.path_env.home = home;
#endif
    char long_path[400];
    memset(long_path, 'a', sizeof long_path);
    long_path[sizeof long_path - 1] = '\0';
    static const char *many[SHIMMY_UNINSTALL_MAX_PRESERVED + 1];
    for (size_t i = 0; i < SHIMMY_UNINSTALL_MAX_PRESERVED + 1; ++i)
        many[i] = "saves";
    const char *climbing[] = {"saves", "mods/../../other"};
    const char *too_long[] = {"saves", long_path};
    const char *dotted[] = {"saves", "save..old"};
    struct {
        const char *const *paths;
        size_t count;
        bool ok;
        const char *what;
    } cases[] = {
        {climbing, 2, false, "a climbing user path refuses the plan"},
        {too_long, 2, false, "an overlong user path refuses the plan"},
        {many, SHIMMY_UNINSTALL_MAX_PRESERVED + 1, false, "too many user paths refuse the plan"},
        {dotted, 2, true, "two dots inside a name are a plain name"},
    };
    ShimmyUninstallPlan *plan = (ShimmyUninstallPlan *)malloc(sizeof *plan);
    for (size_t i = 0; plan && i < sizeof cases / sizeof cases[0]; ++i) {
        ShimmyGameDescriptor desc = k_desc;
        desc.preserved_user_paths = cases[i].paths;
        desc.preserved_user_path_count = cases[i].count;
        ShimmyPaths paths;
        char err[512];
        check(shimmy_paths_resolve_with(&desc, dir, &env.path_env, &paths, err, sizeof err), "unkeepable resolves");
        check(shimmy_uninstall_plan(&desc, &paths, SHIMMY_UNINSTALL_KEEP_USER_DATA, &env, plan, err, sizeof err) ==
                  cases[i].ok,
              cases[i].what);
    }
    free(plan);
    check(has(dir, "saves/a.sav"), "a refused plan removes nothing");
}

static void test_args(const char *scratch)
{
    char long_dir[SHIMMY_PATHS_MAX + 8];
    memset(long_dir, 'd', sizeof long_dir);
    long_dir[0] = '/';
    long_dir[sizeof long_dir - 1] = '\0';
    ShimmyUninstallArgs long_args;
    char long_err[256];
    char *too_long[] = {(char *)"game", (char *)"--uninstall", (char *)"--install-dir", long_dir, NULL};
    check(!shimmy_uninstall_parse_args(4, too_long, &long_args, long_err, sizeof long_err) &&
              strstr(long_err, "too long"),
          "an overlong folder is refused, never cut");

    ShimmyUninstallArgs a;
    char err[256];
    char *none[] = {(char *)"game", NULL};
    check(shimmy_uninstall_parse_args(1, none, &a, err, sizeof err) && !a.uninstall, "no flag is no uninstall");

    char *gui[] = {(char *)"game", (char *)"--uninstall", NULL};
    check(shimmy_uninstall_parse_args(2, gui, &a, err, sizeof err) && a.uninstall && !a.silent && !a.choice_given,
          "--uninstall alone opens the dialog");

    char *silent_keep[] = {(char *)"game", (char *)"--uninstall", (char *)"--silent", (char *)"--keep-user-data",
                           (char *)"--install-dir", (char *)"/games/game", NULL};
    check(shimmy_uninstall_parse_args(6, silent_keep, &a, err, sizeof err) && a.silent && a.choice_given &&
              a.choice == SHIMMY_UNINSTALL_KEEP_USER_DATA && strcmp(a.install_dir, "/games/game") == 0,
          "silent keep parses");

    char *eq[] = {(char *)"game", (char *)"--uninstall", (char *)"--remove-everything", (char *)"--install-dir=/x y", NULL};
    check(shimmy_uninstall_parse_args(4, eq, &a, err, sizeof err) && a.choice == SHIMMY_UNINSTALL_REMOVE_EVERYTHING &&
              strcmp(a.install_dir, "/x y") == 0,
          "--install-dir= parses");

    char *silent_none[] = {(char *)"game", (char *)"--uninstall", (char *)"--silent", NULL};
    check(!shimmy_uninstall_parse_args(3, silent_none, &a, err, sizeof err) && strstr(err, "--silent needs"),
          "silent without a choice is refused");
    char *both[] = {(char *)"game", (char *)"--uninstall", (char *)"--keep-user-data", (char *)"--remove-everything", NULL};
    check(!shimmy_uninstall_parse_args(4, both, &a, err, sizeof err), "both choices are refused");
    char *unknown[] = {(char *)"game", (char *)"--uninstall", (char *)"--force", NULL};
    check(!shimmy_uninstall_parse_args(3, unknown, &a, err, sizeof err) && strstr(err, "--force"),
          "an unknown flag is refused by name");
    char *missing[] = {(char *)"game", (char *)"--uninstall", (char *)"--install-dir", NULL};
    check(!shimmy_uninstall_parse_args(3, missing, &a, err, sizeof err), "a missing folder value is refused");

    check(shimmy_uninstall_main(&k_desc, 1, none) == -1, "main answers -1 for a normal start");
    check(shimmy_uninstall_main(&k_desc, 3, unknown) == 2, "main answers 2 for a bad command line");

    /* Silent mode end to end on a Portable copy, the one mode that never touches OS folders. */
    char dir[1024];
    char outside[1024];
    build_portable(dir, sizeof dir, scratch, outside, sizeof outside);
    char *run[] = {(char *)"game", (char *)"--uninstall", (char *)"--silent", (char *)"--keep-user-data",
                   (char *)"--install-dir", dir, NULL};
    check(shimmy_uninstall_main(&k_desc, 6, run) == 0, "silent portable uninstall answers 0");
    check(!has(dir, binary_name()) && has(dir, "user/settings.cfg"), "silent keep removed the game and kept user/");
    check(shimmy_fs_exists(outside), "silent mode left the sibling file");

    /* A relative --install-dir resolves against the current folder. */
    build_portable(dir, sizeof dir, scratch, outside, sizeof outside);
    check(change_dir(scratch) == 0, "the test moves into the scratch folder");
    char rel[64];
    snprintf(rel, sizeof rel, "portable-parent%sUninstall Test Game", SHIMMY_SEP_STR);
    char *run_rel[] = {(char *)"game", (char *)"--uninstall", (char *)"--silent", (char *)"--remove-everything",
                       (char *)"--install-dir", rel, NULL};
    check(shimmy_uninstall_main(&k_desc, 6, run_rel) == 0, "silent uninstall of a relative folder answers 0");
    check(!shimmy_fs_exists(dir), "the relative folder resolved and was removed");
    check(shimmy_fs_exists(outside), "the sibling file stays after a relative uninstall");
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: test_shimmy_uninstall <scratch folder>\n");
        return 2;
    }
    const char *scratch = argv[1];
    if (!shimmy_desktop_mkdir_p(scratch, NULL, 0)) {
        fprintf(stderr, "cannot create %s\n", scratch);
        return 2;
    }
    check(strcmp(shimmy_uninstall_choice_name(SHIMMY_UNINSTALL_KEEP_USER_DATA), "Keep User Data") == 0, "keep name");
    check(strcmp(shimmy_uninstall_choice_name(SHIMMY_UNINSTALL_REMOVE_EVERYTHING), "Remove Everything") == 0,
          "everything name");
    test_standard_keep(scratch);
    test_standard_everything(scratch);
    test_portable(scratch);
    test_refusals(scratch);
#if !defined(_WIN32)
    test_fs_links_and_lists(scratch);
    test_symlink_safety(scratch);
#endif
    test_unkeepable_paths(scratch);
    test_args(scratch);
    printf("test_shimmy_uninstall: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
