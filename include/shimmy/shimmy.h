/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_H
#define SHIMMY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SHIMMY_EDITION_KEY_MAX 64
#define SHIMMY_EDITION_LABEL_MAX 128

/* Support page the Ko-fi badge opens on the installer Finish screen and the uninstaller completion
 * screen when a descriptor names none. */
#define SHIMMY_DEFAULT_SUPPORT_URL "https://ko-fi.com/moalawi"

typedef enum {
    SHIMMY_PLATFORM_LINUX = 0,
    SHIMMY_PLATFORM_WINDOWS = 1,
    SHIMMY_PLATFORM_ANDROID = 2
} ShimmyPlatform;

typedef enum {
    SHIMMY_VER_FRESH = 0,
    SHIMMY_VER_UPGRADE = 1,
    SHIMMY_VER_SAME = 2,
    SHIMMY_VER_DOWNGRADE = 3,
    SHIMMY_VER_UNKNOWN = 4
} ShimmyVersionRelation;

typedef enum {
    SHIMMY_TONE_NEUTRAL = 0,
    SHIMMY_TONE_POSITIVE = 1,
    SHIMMY_TONE_WARNING = 2
} ShimmyTone;

typedef struct ShimmyGameDescriptor ShimmyGameDescriptor;

typedef struct {
    const char *key;   /* Subdirectory key, e.g. "us", "eu", "jp" */
    const char *label; /* Display label, e.g. "North America (US)" */
} ShimmyEdition;

typedef void (*ShimmyProgressFn)(int percent, const char *stage, void *userdata);

/* Validates user-supplied ROM or disc image media.
 * May populate out_edition_key and out_edition_label when multi-edition media is supported. */
typedef bool (*ShimmyValidateMediaFn)(const char *path,
                                      char *out_edition_key,
                                      size_t out_edition_key_cap,
                                      char *out_edition_label,
                                      size_t out_edition_label_cap,
                                      char *err,
                                      size_t err_cap,
                                      void *userdata);

/* Extracts game assets from source_path into stage_dir. */
typedef bool (*ShimmyExtractMediaFn)(const char *source_path,
                                     const char *stage_dir,
                                     const char *expected_edition,
                                     ShimmyProgressFn progress_cb,
                                     void *progress_userdata,
                                     char *err,
                                     size_t err_cap,
                                     void *userdata);

/* Extracts game assets from every validated media path of a multi-media set into stage_dir.
 * paths holds path_count entries in the order the player added them. */
typedef bool (*ShimmyExtractMediaSetFn)(const char *const *paths,
                                        size_t path_count,
                                        const char *stage_dir,
                                        ShimmyProgressFn progress_cb,
                                        void *progress_userdata,
                                        char *err,
                                        size_t err_cap,
                                        void *userdata);

/* Optional hook to place the standalone clean game binary into install_dir. */
typedef bool (*ShimmyInstallBinaryFn)(const ShimmyGameDescriptor *desc,
                                      const char *install_dir,
                                      const char *edition_key,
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

struct ShimmyGameDescriptor {
    const char *id;              /* Lowercase package slug, e.g. "examplegame" */
    const char *title;           /* Display name, e.g. "Example Game" */
    const char *version;         /* Target version string, e.g. "1.0.0" */
    const char *executable_name; /* Standalone game binary base name (defaults to id) */
    uint32_t accent_rgb;         /* Brand accent color 0xRRGGBB */
    const char *media_label;     /* e.g. "ROM files" or "Disc image" */
    const char *media_filter;    /* Semicolon-delimited patterns, e.g. "*.z64;*.iso;*.chd" */

    /* Separate embedded PNG assets for installer chrome, installed game icon, and header banner. */
    const uint8_t *installer_icon_png;
    size_t installer_icon_png_size;
    const uint8_t *game_icon_png;
    size_t game_icon_png_size;
    const uint8_t *title_banner_png;
    size_t title_banner_png_size;

    /* Optional per-edition subdirectory table (NULL and 0 for single-root installs). */
    const ShimmyEdition *editions;
    size_t edition_count;

    /* Relative paths kept untouched during in-place upgrade and uninstall (e.g. saves, mods). */
    const char *const *preserved_user_paths;
    size_t preserved_user_path_count;

    /* Pluggable game callbacks and opaque context. */
    void *userdata;
    ShimmyValidateMediaFn validate_media;
    ShimmyExtractMediaFn extract_media;
    ShimmyInstallBinaryFn install_binary;
    ShimmyRegisterShortcutsFn register_shortcuts;
    ShimmyLaunchGameFn launch_game;

    /* New issue page for the crash dialog's Report Issue button, e.g.
     * "https://example.org/owner/game/issues/new". NULL hides the button. */
    const char *issue_url;

    /* Support page opened from the clickable Ko-fi badge at the end of install and uninstall.
     * NULL or empty uses SHIMMY_DEFAULT_SUPPORT_URL. */
    const char *support_url;

    /* Multi-media selection. When true, Welcome keeps a list of up to SHIMMY_MAX_MEDIA_ITEMS
     * validated paths (one per edition key, else one per normalized path) with Add and Clear.
     * A multi-media install is single-root: assets, version.txt and the binary go to install_dir,
     * and the fallback extract_media call for an edition item stages into <edition_key>/. */
    bool multi_media;

    /* Optional. Extracts the whole set in one call and wins over extract_media when set. A
     * single-media descriptor gets a one-path set. NULL falls back to extract_media per item. */
    ShimmyExtractMediaSetFn extract_media_set;

    /* Optional. When set, the wizard runs in place: it skips the install folder and the shortcut
     * options, extracts straight into this folder and launches in process. shimmy_firstrun_ensure
     * sets it on its private copy of the descriptor. A game leaves it NULL. */
    const char *first_run_dir;

    /* Layout version of what extract_media writes into packs/<edition_key>/. Raise it when a
     * release changes that layout, so an older pack is replaced instead of booted. A release that
     * only changes code keeps it. 0 means 1. */
    uint32_t pack_schema_version;

    /* Thin ROM-inbox mode. When true, Shimmy performs zero heavy asset extraction: it prepares
     * standard user subdirectories (roms, games, overrides, mods, config, saves, cache, logs,
     * crashes) and copies validated media files directly into <USER_DIR>/roms/ for the engine to
     * unpack on first launch. */
    bool roms_inbox;
};

typedef struct {
    ShimmyVersionRelation relation;
    ShimmyTone tone;
    const char *label;
} ShimmyVersionSummary;

/* Compares an installed version string (NULL or empty for fresh install) against
 * the target version string and returns relation, semantic color tone, and short label. */
ShimmyVersionSummary shimmy_compare_versions(const char *installed, const char *target);

/* Detects an installed version from version.txt in install_dir (root or per-edition subdir).
 * Returns true if a non-empty version string was found and written into out_version. */
bool shimmy_detect_installed_version(const ShimmyGameDescriptor *desc,
                                     const char *install_dir,
                                     const char *edition_key,
                                     char *out_version,
                                     size_t out_cap);

/* Answers desc->pack_schema_version, or 1 when it is 0 or desc is NULL. */
uint32_t shimmy_pack_schema_version(const ShimmyGameDescriptor *desc);

/* Looks up a configured edition by key. Returns NULL if not found or single-root. */
const ShimmyEdition *shimmy_find_edition(const ShimmyGameDescriptor *desc, const char *key);

/* Answers the game title shown in windows and reports, or "Game" when the descriptor has none. */
const char *shimmy_display_title(const ShimmyGameDescriptor *desc);

/* Answers desc->support_url when it is set and not empty, else SHIMMY_DEFAULT_SUPPORT_URL. */
const char *shimmy_support_url(const ShimmyGameDescriptor *desc);

/* Returns the compile-time host platform. */
ShimmyPlatform shimmy_platform_current(void);

/* Launches the native 2-pane desktop GUI wizard for the current platform.
 * Returns 0 on success or user cancel, non-zero on initialization failure. */
int shimmy_run_gui(const ShimmyGameDescriptor *desc);

/* The whole installer main(). --version prints "<title> installer <version>" and answers 0. Any
 * uninstall flag (--uninstall, --keep-user-data, --remove-everything, --silent) goes to
 * shimmy_uninstall_main with --uninstall implied when absent. Anything else runs shimmy_run_gui.
 * Answers the process exit code. A build without a desktop GUI answers 1 for the GUI route. */
int shimmy_installer_main(const ShimmyGameDescriptor *desc, int argc, char **argv);

#ifdef __cplusplus
}
#endif

#endif
