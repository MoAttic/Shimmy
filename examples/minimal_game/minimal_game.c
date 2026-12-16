/* SPDX-License-Identifier: MIT */
/* The standalone game binary a port ships. It shows the start order every port follows:
 * uninstaller, crash helper, paths, pending crash report, crash capture, then the game. */
#include "shimmy/crash.h"
#include "shimmy/paths.h"
#include "shimmy/shimmy.h"
#include "shimmy/uninstall.h"

#include <stdio.h>
#include <string.h>

static const char *const k_preserved[] = {"saves", "memcards", "mods", "settings.ini"};

static const ShimmyGameDescriptor k_game = {
    .id = "minimal-game",
    .title = "Minimal Game",
    .version = "1.0.0",
    .executable_name = "minimal_game",
    .accent_rgb = 0x2563EBu,
    .preserved_user_paths = k_preserved,
    .preserved_user_path_count = 4,
    .issue_url = "https://example.org/owner/minimal-game/issues/new",
};

int main(int argc, char **argv)
{
    /* 1. "minimal_game --uninstall [--silent --keep-user-data|--remove-everything]". */
    int rc = shimmy_uninstall_main(&k_game, argc, argv);
    if (rc >= 0)
        return rc;

    /* 2. Paths decide Standard or Portable from portable.txt beside the binary. */
    ShimmyPaths paths;
    char err[512];
    if (!shimmy_paths_resolve(&k_game, &paths, err, sizeof err) || !shimmy_paths_ensure(&paths, err, sizeof err)) {
        fprintf(stderr, "minimal_game: %s\n", err);
        return 1;
    }

    /* 3. Headless is an explicit flag. Shimmy never guesses it from the environment. */
    bool headless = argc > 1 && strcmp(argv[1], "--headless") == 0;
    ShimmyCrashConfig crash = {&k_game, paths.crash_dir, NULL, SHIMMY_CRASH_PRESENT_NEXT_START, headless};

    /* 4. A pre-spawned helper runs this same binary with the helper flag. */
    rc = shimmy_crash_helper_main(argc, argv, &crash);
    if (rc >= 0)
        return rc;

    /* 5. Show the report from the last run, then capture this run. */
    shimmy_crash_check_pending(&crash);
    if (!shimmy_crash_install(&crash, err, sizeof err))
        fprintf(stderr, "minimal_game: %s\n", err);

    printf("Minimal Game launched cleanly (%s mode, user data: %s)\n", shimmy_install_mode_name(paths.mode),
           paths.user_dir);
    shimmy_crash_uninstall();
    return 0;
}
