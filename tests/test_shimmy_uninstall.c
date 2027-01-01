/* SPDX-License-Identifier: MIT */
/* Uninstaller plans and execution for Standard and Portable installs, Keep User Data and Remove
 * Everything, the folder refusals and the command line. Every file lives in memory. */
#include "shimmy/desktop.h"
#include "shimmy/paths.h"
#include "shimmy/uninstall.h"
#include "memfs.h"
#include "shimmy_fs.h"
#include "must_format.h"
#include "must_alloc.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char s_arg_game[] = "game";
static char s_arg_uninstall[] = "--uninstall";
static char s_arg_install_dir[] = "--install-dir";
static char s_arg_silent[] = "--silent";
static char s_arg_keep_user_data[] = "--keep-user-data";
static char s_arg_games_game[] = "/games/game";
static char s_arg_remove_everything[] = "--remove-everything";
static char s_arg_install_dir_x_y[] = "--install-dir=/x y";
static char s_arg_force[] = "--force";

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
        (void)fprintf(stderr, "join overflow\n");
        exit(2);
    }
}

static void put(const char *dir, const char *rel, const char *text)
{
    char path[1024];
    char parent[1024];
    join(path, sizeof path, dir, rel);
    must_format(parent, sizeof parent, "%s", path);
    char *slash = strrchr(parent, SHIMMY_SEP);
    char *fwd = strrchr(parent, '/');
    if (fwd && (!slash || fwd > slash)) {
        slash = fwd;
    }
    if (slash) {
        *slash = '\0';
    }
    if (!shimmy_desktop_mkdir_p(parent, NULL, 0) || !shimmy_fs_write(path, text, strlen(text), NULL, 0)) {
        (void)fprintf(stderr, "cannot write %s\n", path);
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
        (void)fprintf(stderr, "resolve failed: %s\n", err);
        exit(2);
    }
    must_format(s->crash, sizeof s->crash, "%s", s->paths.crash_dir);
    put(s->crash, "20261216-000000-1/report.txt", "report");
#if defined(_WIN32)
    put(s->paths.user_dir, "profile.dat", "profile");
    char lnk[300];
    must_format(lnk, sizeof lnk, "%s.lnk", k_desc.title);
    put(s->desktop, lnk, "lnk");
    put(s->programs, lnk, "lnk");
#else
    char rel[300];
    must_format(rel, sizeof rel, "applications/%s.desktop", k_desc.id);
    put(s->data_base, rel, "[Desktop Entry]");
    must_format(rel, sizeof rel, "icons/hicolor/256x256/apps/%s.png", k_desc.id);
    put(s->data_base, rel, "png");
    must_format(rel, sizeof rel, "Desktop/%s.desktop", k_desc.id);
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
    for (size_t i = 0; i < p->item_count; ++i) {
        if (p->items[i].action == a && p->items[i].kind == k) {
            n++;
        }
    }
    return n;
}

static void test_standard_keep(const char *scratch)
{
    Standard s;
    build_standard(&s, scratch);
    ShimmyUninstallPlan *plan = (ShimmyUninstallPlan *)must_alloc(sizeof *plan);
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
    must_format(lnk, sizeof lnk, "%s.lnk", k_desc.title);
    check(!has(s.desktop, lnk) && !has(s.programs, lnk), "both shortcuts are gone");
#else
    char rel[300];
    must_format(rel, sizeof rel, "applications/%s.desktop", k_desc.id);
    check(!has(s.data_base, rel), "the menu entry is gone");
    must_format(rel, sizeof rel, "Desktop/%s.desktop", k_desc.id);
    check(!has(s.home, rel), "the Desktop entry is gone");
    must_format(rel, sizeof rel, "icons/hicolor/256x256/apps/%s.png", k_desc.id);
    check(!has(s.data_base, rel), "the menu icon is gone");
    check(has(s.state_game, "other-state.txt"), "other state stays");
#endif
    free(plan);
}

static void test_standard_everything(const char *scratch)
{
    Standard s;
    build_standard(&s, scratch);
    ShimmyUninstallPlan *plan = (ShimmyUninstallPlan *)must_alloc(sizeof *plan);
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

/* Takes every .iso as an image of the player. */
static bool takes_iso(const char *rel_path, void *userdata)
{
    (void)userdata;
    size_t n = strlen(rel_path);
    return n > 4 && strcmp(rel_path + n - 4, ".iso") == 0;
}

/* Both choices keep the player's images at any depth and still remove everything else. */
static void test_player_images(const char *scratch)
{
    static const ShimmyUninstallChoice choices[] = {SHIMMY_UNINSTALL_KEEP_USER_DATA,
                                                    SHIMMY_UNINSTALL_REMOVE_EVERYTHING};
    ShimmyGameDescriptor desc = k_desc;
    desc.is_player_image = takes_iso;
    ShimmyUninstallPlan *plan = (ShimmyUninstallPlan *)must_alloc(sizeof *plan);
    for (size_t i = 0; i < sizeof choices / sizeof choices[0]; ++i) {
        Standard s;
        build_standard(&s, scratch);
        put(s.install, "disc.iso", "player");
        put(s.install, "data/deep/other.iso", "player");
        put(s.paths.user_dir, "library/user.iso", "player");
        put(s.crash, "20261216-000000-1/dropped.iso", "player");
        char err[512];
        check(shimmy_uninstall_plan(&desc, &s.paths, choices[i], &s.env, plan, err, sizeof err),
              "a plan with player images builds");
        char text[8192];
        check(shimmy_uninstall_format_plan(plan, text, sizeof text) > 0 &&
                  strstr(text, "(your disc images stay)") != NULL,
              "the listing says disc images stay");
        ShimmyUninstallResult r;
        check(shimmy_uninstall_execute(plan, &r) && r.failed == 0, "a plan with player images executes");
        check(has(s.install, "disc.iso") && has(s.install, "data/deep/other.iso"),
              "images in the install folder stay");
        check(has(s.paths.user_dir, "library/user.iso"), "an image in the data folder stays");
        check(has(s.crash, "20261216-000000-1/dropped.iso"), "an image in the crash folder stays");
        check(!has(s.install, binary_name()) && !has(s.install, "version.txt") &&
                  !has(s.install, "data/assets.bin") && !has(s.install, "data/deep/more.bin"),
              "game files beside the images are gone");
        bool keep = choices[i] == SHIMMY_UNINSTALL_KEEP_USER_DATA;
        check(has(s.install, "saves/slot1.sav") == keep, "saves follow the choice");
        check(has(s.crash, "20261216-000000-1/report.txt") == keep, "crash reports follow the choice");
    }

    /* With no image anywhere, Remove Everything leaves no folder behind. */
    Standard s;
    build_standard(&s, scratch);
    char err[512];
    ShimmyUninstallResult r;
    check(shimmy_uninstall_plan(&desc, &s.paths, SHIMMY_UNINSTALL_REMOVE_EVERYTHING, &s.env, plan, err, sizeof err) &&
              shimmy_uninstall_execute(plan, &r),
          "remove everything without images executes");
    check(!shimmy_fs_exists(s.install) && !shimmy_fs_exists(s.crash), "no folder stays without images");

    /* A linked install folder is unlinked and what it leads to is never walked. */
    char dir[1024];
    char outside[1024];
    join(dir, sizeof dir, scratch, "image-linked-install");
    join(outside, sizeof outside, scratch, "image-link-target");
    shimmy_fs_remove_tree(dir, NULL, 0);
    shimmy_fs_remove_tree(outside, NULL, 0);
    fill_install(outside);
    check(memfs_link(outside, dir), "install link created");
    ShimmyUninstallEnv env;
    memset(&env, 0, sizeof env);
    env.path_env.home = s.home;
    env.path_env.local_app_data = s.local;
    env.windows_desktop_dir = s.desktop;
    env.windows_programs_dir = s.programs;
    ShimmyPaths paths;
    check(shimmy_paths_resolve_with(&desc, dir, &env.path_env, &paths, err, sizeof err) &&
              shimmy_uninstall_plan(&desc, &paths, SHIMMY_UNINSTALL_REMOVE_EVERYTHING, &env, plan, err, sizeof err) &&
              shimmy_uninstall_execute(plan, &r),
          "a linked install uninstalls");
    check(!shimmy_fs_exists(dir) && has(outside, "data/assets.bin"), "only the link goes");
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
    must_format(desktop_rel, sizeof desktop_rel, "Desktop/%s.desktop", k_desc.id);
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
    ShimmyUninstallPlan *plan = (ShimmyUninstallPlan *)must_alloc(sizeof *plan);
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
    ShimmyUninstallPlan *plan = (ShimmyUninstallPlan *)must_alloc(sizeof *plan);
    char err[512];

#if defined(_WIN32)
    must_format(paths.install_dir, sizeof paths.install_dir, "C:\\");
#else
    must_format(paths.install_dir, sizeof paths.install_dir, "/");
#endif
    check(!shimmy_uninstall_plan(&k_desc, &paths, SHIMMY_UNINSTALL_REMOVE_EVERYTHING, &env, plan, err, sizeof err),
          "a root is refused");
    must_format(paths.install_dir, sizeof paths.install_dir, "relative/game");
    check(!shimmy_uninstall_plan(&k_desc, &paths, SHIMMY_UNINSTALL_REMOVE_EVERYTHING, &env, plan, err, sizeof err),
          "a relative folder is refused");

    char unmarked[1024];
    join(unmarked, sizeof unmarked, scratch, "unmarked");
    shimmy_fs_remove_tree(unmarked, NULL, 0);
    put(unmarked, "holiday-photos/1.jpg", "jpg");
    must_format(paths.install_dir, sizeof paths.install_dir, "%s", unmarked);
    check(!shimmy_uninstall_plan(&k_desc, &paths, SHIMMY_UNINSTALL_REMOVE_EVERYTHING, &env, plan, err, sizeof err),
          "a folder with no game marker is refused");
    check(strstr(err, "not a game install") != NULL, "the refusal says why");
    check(has(unmarked, "holiday-photos/1.jpg"), "a refused folder is untouched");

#if !defined(_WIN32)
    char home[1024];
    join(home, sizeof home, scratch, "refuse-home");
    put(home, "version.txt", "1.0.0");
    env.path_env.home = home;
    must_format(paths.install_dir, sizeof paths.install_dir, "%s", home);
    check(!shimmy_uninstall_plan(&k_desc, &paths, SHIMMY_UNINSTALL_REMOVE_EVERYTHING, &env, plan, err, sizeof err),
          "the home folder is refused even with a version.txt");
    char data_base[1024];
    join(data_base, sizeof data_base, home, ".local/share");
    put(data_base, "version.txt", "1.0.0");
    must_format(paths.install_dir, sizeof paths.install_dir, "%s", data_base);
    check(!shimmy_uninstall_plan(&k_desc, &paths, SHIMMY_UNINSTALL_REMOVE_EVERYTHING, &env, plan, err, sizeof err),
          "the data base folder is refused");
#endif
    check(!shimmy_uninstall_plan(NULL, &paths, SHIMMY_UNINSTALL_REMOVE_EVERYTHING, &env, plan, err, sizeof err),
          "a missing descriptor is refused");
    free(plan);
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
    check(memfs_link(outside, link), "symlink created");
    char home[1024];
    join(home, sizeof home, scratch, "symlink-home");
    ShimmyUninstallEnv env;
    memset(&env, 0, sizeof env);
    env.path_env.home = home;
    env.path_env.local_app_data = home;
    env.windows_desktop_dir = home;
    env.windows_programs_dir = home;
    ShimmyPaths paths;
    char err[512];
    check(shimmy_paths_resolve_with(&k_desc, dir, &env.path_env, &paths, err, sizeof err), "symlink install resolves");
    ShimmyUninstallPlan *plan = (ShimmyUninstallPlan *)must_alloc(sizeof *plan);
    check(shimmy_uninstall_plan(&k_desc, &paths, SHIMMY_UNINSTALL_REMOVE_EVERYTHING, &env, plan, err, sizeof err),
          "symlink plan builds");
    ShimmyUninstallResult r;
    check(shimmy_uninstall_execute(plan, &r), "symlink plan executes");
    check(!shimmy_fs_exists(dir), "the install folder and its link are gone");
    check(has(outside, "precious.txt"), "the link target is never followed");
    free(plan);
}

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
    for (size_t i = 0; i < SHIMMY_UNINSTALL_MAX_PRESERVED + 1; ++i) {
        many[i] = "saves";
    }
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
    ShimmyUninstallPlan *plan = (ShimmyUninstallPlan *)must_alloc(sizeof *plan);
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
    char *too_long[] = {s_arg_game, s_arg_uninstall, s_arg_install_dir, long_dir, NULL};
    check(!shimmy_uninstall_parse_args(4, too_long, &long_args, long_err, sizeof long_err) &&
              strstr(long_err, "too long"),
          "an overlong folder is refused, never cut");

    ShimmyUninstallArgs a;
    char err[256];
    char *none[] = {s_arg_game, NULL};
    check(shimmy_uninstall_parse_args(1, none, &a, err, sizeof err) && !a.uninstall, "no flag is no uninstall");

    char *gui[] = {s_arg_game, s_arg_uninstall, NULL};
    check(shimmy_uninstall_parse_args(2, gui, &a, err, sizeof err) && a.uninstall && !a.silent && !a.choice_given,
          "--uninstall alone opens the dialog");

    char *silent_keep[] = {s_arg_game, s_arg_uninstall, s_arg_silent, s_arg_keep_user_data,
                           s_arg_install_dir, s_arg_games_game, NULL};
    check(shimmy_uninstall_parse_args(6, silent_keep, &a, err, sizeof err) && a.silent && a.choice_given &&
              a.choice == SHIMMY_UNINSTALL_KEEP_USER_DATA && strcmp(a.install_dir, "/games/game") == 0,
          "silent keep parses");

    char *eq[] = {s_arg_game, s_arg_uninstall, s_arg_remove_everything, s_arg_install_dir_x_y, NULL};
    check(shimmy_uninstall_parse_args(4, eq, &a, err, sizeof err) && a.choice == SHIMMY_UNINSTALL_REMOVE_EVERYTHING &&
              strcmp(a.install_dir, "/x y") == 0,
          "--install-dir= parses");

    char *silent_none[] = {s_arg_game, s_arg_uninstall, s_arg_silent, NULL};
    check(!shimmy_uninstall_parse_args(3, silent_none, &a, err, sizeof err) && strstr(err, "--silent needs"),
          "silent without a choice is refused");
    char *both[] = {s_arg_game, s_arg_uninstall, s_arg_keep_user_data, s_arg_remove_everything, NULL};
    check(!shimmy_uninstall_parse_args(4, both, &a, err, sizeof err), "both choices are refused");
    char *unknown[] = {s_arg_game, s_arg_uninstall, s_arg_force, NULL};
    check(!shimmy_uninstall_parse_args(3, unknown, &a, err, sizeof err) && strstr(err, "--force"),
          "an unknown flag is refused by name");
    char *missing[] = {s_arg_game, s_arg_uninstall, s_arg_install_dir, NULL};
    check(!shimmy_uninstall_parse_args(3, missing, &a, err, sizeof err), "a missing folder value is refused");

    check(shimmy_uninstall_main(&k_desc, 1, none) == -1, "main answers -1 for a normal start");
    check(shimmy_uninstall_main(&k_desc, 3, unknown) == 2, "main answers 2 for a bad command line");

    /* Silent mode end to end on a Portable copy, the one mode that never touches OS folders. */
    char dir[1024];
    char outside[1024];
    build_portable(dir, sizeof dir, scratch, outside, sizeof outside);
    char *run[] = {s_arg_game, s_arg_uninstall, s_arg_silent, s_arg_keep_user_data,
                   s_arg_install_dir, dir, NULL};
    check(shimmy_uninstall_main(&k_desc, 6, run) == 0, "silent portable uninstall answers 0");
    check(!has(dir, binary_name()) && has(dir, "user/settings.cfg"), "silent keep removed the game and kept user/");
    check(shimmy_fs_exists(outside), "silent mode left the sibling file");
}

int main(void)
{
    static const char scratch[] = MEMFS_ROOT;
    memfs_start();
    check(strcmp(shimmy_uninstall_choice_name(SHIMMY_UNINSTALL_KEEP_USER_DATA), "Keep User Data") == 0, "keep name");
    check(strcmp(shimmy_uninstall_choice_name(SHIMMY_UNINSTALL_REMOVE_EVERYTHING), "Remove Everything") == 0,
          "everything name");
    test_standard_keep(scratch);
    test_standard_everything(scratch);
    test_player_images(scratch);
    test_portable(scratch);
    test_refusals(scratch);
    test_symlink_safety(scratch);
    test_unkeepable_paths(scratch);
    test_args(scratch);
    memfs_stop();
    printf("test_shimmy_uninstall: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
