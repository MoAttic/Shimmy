/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_H
#define SHIMMY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Support page the Ko-fi badge opens on the installer Finish screen and the uninstaller completion
 * screen when a descriptor names none. */
#define SHIMMY_DEFAULT_SUPPORT_URL "https://ko-fi.com/moalawi"

/** The operating system a build runs on. */
typedef enum {
    SHIMMY_PLATFORM_LINUX = 0,
    SHIMMY_PLATFORM_WINDOWS = 1,
    SHIMMY_PLATFORM_ANDROID = 2
} ShimmyPlatform;

/** How an install compares with the version already there. */
typedef enum {
    SHIMMY_VER_FRESH = 0,
    SHIMMY_VER_UPGRADE = 1,
    SHIMMY_VER_SAME = 2,
    SHIMMY_VER_DOWNGRADE = 3,
    SHIMMY_VER_UNKNOWN = 4
} ShimmyVersionRelation;

/** The color tone of a status message. */
typedef enum {
    SHIMMY_TONE_NEUTRAL = 0,
    SHIMMY_TONE_POSITIVE = 1,
    SHIMMY_TONE_WARNING = 2
} ShimmyTone;

typedef struct ShimmyGameDescriptor ShimmyGameDescriptor;

typedef void (*ShimmyProgressFn)(int percent, const char *stage, void *userdata);

/* Optional hook to place the standalone clean game binary into install_dir. */
typedef bool (*ShimmyInstallBinaryFn)(const ShimmyGameDescriptor *desc,
                                      const char *install_dir,
                                      char *err,
                                      size_t err_cap,
                                      void *userdata);

/* Optional hook to register platform shortcuts (defaults to Shimmy desktop helper). */
typedef bool (*ShimmyRegisterShortcutsFn)(const ShimmyGameDescriptor *desc,
                                          const char *install_dir,
                                          const char *binary_path,
                                          const char *icon_path,
                                          bool create_desktop_shortcut,
                                          bool create_menu_shortcut,
                                          char *err,
                                          size_t err_cap,
                                          void *userdata);

/* Optional hook to launch the standalone game binary (defaults to Shimmy desktop helper). */
typedef bool (*ShimmyLaunchGameFn)(const ShimmyGameDescriptor *desc,
                                   const char *install_dir,
                                   const char *binary_path,
                                   char *err,
                                   size_t err_cap,
                                   void *userdata);

/* Tells whether a file is a disc or ROM image of the player. rel_path is '/' separated and starts at
 * the folder the uninstall removes. userdata is that of the descriptor. */
typedef bool (*ShimmyPlayerImageFn)(const char *rel_path, void *userdata);

/** Everything a game tells the kit about itself. */
struct ShimmyGameDescriptor {
    const char *id;              /* Lowercase package slug, e.g. "examplegame" */
    const char *title;           /* Display name, e.g. "Example Game" */
    const char *version;         /* Target version string, e.g. "1.0.0" */
    const char *executable_name; /* Standalone game binary base name (defaults to id) */
    uint32_t accent_rgb;         /* Brand accent color 0xRRGGBB */

    /* Separate embedded PNG assets for installer chrome, installed game icon, and header banner. */
    const uint8_t *installer_icon_png;
    size_t installer_icon_png_size;
    const uint8_t *game_icon_png;
    size_t game_icon_png_size;
    const uint8_t *title_banner_png;
    size_t title_banner_png_size;

    /* Relative paths the uninstaller keeps with the player's data (e.g. saves, mods). */
    const char *const *preserved_user_paths;
    size_t preserved_user_path_count;

    /* Pluggable game callbacks and opaque context. */
    void *userdata;
    ShimmyInstallBinaryFn install_binary;
    ShimmyRegisterShortcutsFn register_shortcuts;
    ShimmyLaunchGameFn launch_game;

    /* New issue page for the crash dialog's Report Issue button, e.g.
     * "https://example.org/owner/game/issues/new". NULL hides the button. */
    const char *issue_url;

    /* Support page opened from the clickable Ko-fi badge at the end of install and uninstall.
     * NULL or empty uses SHIMMY_DEFAULT_SUPPORT_URL. */
    const char *support_url;

    /* Tells the uninstaller that a file is a disc or ROM image of the player. No uninstall choice
     * removes such a file from a folder it removes. NULL when the game takes none. */
    ShimmyPlayerImageFn is_player_image;
};

/** The version banner of the install options. */
typedef struct {
    ShimmyVersionRelation relation;
    ShimmyTone tone;
    const char *label;
} ShimmyVersionSummary;

/** Compares an installed version string (NULL or empty for fresh install) against
 * the target version string and returns relation, semantic color tone, and short label. */
ShimmyVersionSummary shimmy_compare_versions(const char *installed, const char *target);

/** Answers the game title shown in windows and reports, or "Game" when the descriptor has none. */
const char *shimmy_display_title(const ShimmyGameDescriptor *desc);

/** Answers desc->support_url when it is set and not empty, else SHIMMY_DEFAULT_SUPPORT_URL. */
const char *shimmy_support_url(const ShimmyGameDescriptor *desc);

/** Returns the compile-time host platform. */
ShimmyPlatform shimmy_platform_current(void);

/** Launches the native 2-pane desktop GUI wizard for the current platform.
 * Returns 0 on success or user cancel, non-zero on initialization failure. */
int shimmy_run_gui(const ShimmyGameDescriptor *desc);

/** The whole installer main(). --version prints "<title> installer <version>" and answers 0. Any
 * uninstall flag (--uninstall, --keep-user-data, --remove-everything, --silent) goes to
 * shimmy_uninstall_main with --uninstall implied when absent. Anything else runs shimmy_run_gui.
 * Answers the process exit code. A build without a desktop GUI answers 1 for the GUI route. */
int shimmy_installer_main(const ShimmyGameDescriptor *desc, int argc, char **argv);

#endif
