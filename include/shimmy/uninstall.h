/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_UNINSTALL_H
#define SHIMMY_UNINSTALL_H

/* Shared uninstaller engine, dialog and command line.
 *
 * One plan describes every path the uninstall touches and whether it is removed or kept. The plan
 * is built from the game descriptor and the resolved ShimmyPaths, so Standard and Portable installs
 * share one engine:
 *
 *  Standard  Removes the install folder (except preserved_user_paths when keeping user data),
 *            the Desktop and menu shortcuts and the menu icon. Keep User Data leaves the per-user
 *            data and crash folders. Remove Everything deletes them too.
 *  Portable  Removes the install folder (except user/ and preserved_user_paths when keeping user
 *            data). Nothing outside that folder is ever touched, because Portable never wrote there.
 *
 * Player images. A file the descriptor's is_player_image answers true for stays under both choices,
 * at any depth of the install, user data and crash folders, with the folders above it.
 *
 * Refusals. The plan refuses an install folder that is a root, the home folder, an OS data base
 * folder, or a folder that holds neither version.txt, portable.txt nor the game binary.
 *
 * Command line. shimmy_uninstall_main handles:
 *   --uninstall                 Required. Without it the call answers -1 and the game starts.
 *   --keep-user-data            Keep saves, settings, mods and crash reports.
 *   --remove-everything         Remove user data too.
 *   --silent                    No window. Needs one of the two choices above.
 *   --install-dir <path>        Install folder. Defaults to the running binary's folder. */

#include "shimmy/paths.h"
#include "shimmy/shimmy.h"

#include <stdbool.h>
#include <stddef.h>

#define SHIMMY_UNINSTALL_MAX_ITEMS 48
#define SHIMMY_UNINSTALL_MAX_PRESERVED 32
#define SHIMMY_UNINSTALL_PRESERVED_PATH_MAX 256
#define SHIMMY_UNINSTALL_ERROR_MAX 512

/** What the player keeps when uninstalling. */
typedef enum {
    SHIMMY_UNINSTALL_KEEP_USER_DATA = 0,
    SHIMMY_UNINSTALL_REMOVE_EVERYTHING = 1
} ShimmyUninstallChoice;

/** What an uninstall does with one path. */
typedef enum {
    SHIMMY_UNINSTALL_REMOVE_TREE = 0,      /* Remove the folder and everything under it. */
    SHIMMY_UNINSTALL_REMOVE_TREE_KEEP = 1, /* Remove the folder except kept paths and player images. */
    SHIMMY_UNINSTALL_REMOVE_FILE = 2,      /* Remove one file. */
    SHIMMY_UNINSTALL_REMOVE_IF_EMPTY = 3,  /* Remove the folder only when nothing is left in it. */
    SHIMMY_UNINSTALL_KEEP = 4              /* Listed for the player, never touched. */
} ShimmyUninstallAction;

/** What one path of an uninstall plan holds. */
typedef enum {
    SHIMMY_UNINSTALL_ITEM_INSTALL = 0,
    SHIMMY_UNINSTALL_ITEM_USER_DATA = 1,
    SHIMMY_UNINSTALL_ITEM_CRASH_REPORTS = 2,
    SHIMMY_UNINSTALL_ITEM_SHORTCUT = 3,
    SHIMMY_UNINSTALL_ITEM_ICON = 4,
    SHIMMY_UNINSTALL_ITEM_PRESERVED = 5
} ShimmyUninstallItemKind;

/** One path of an uninstall plan and its fate. */
typedef struct {
    ShimmyUninstallAction action;
    ShimmyUninstallItemKind kind;
    char path[SHIMMY_PATHS_MAX];
} ShimmyUninstallItem;

/** Every path an uninstall touches. */
typedef struct {
    const ShimmyGameDescriptor *desc;
    ShimmyPaths paths;
    ShimmyUninstallChoice choice;
    ShimmyUninstallItem items[SHIMMY_UNINSTALL_MAX_ITEMS];
    size_t item_count;
    /* Relative paths under install_dir kept by REMOVE_TREE_KEEP. */
    char preserved[SHIMMY_UNINSTALL_MAX_PRESERVED][SHIMMY_UNINSTALL_PRESERVED_PATH_MAX];
    size_t preserved_count;
} ShimmyUninstallPlan;

/** What an executed uninstall removed, kept and failed on. */
typedef struct {
    size_t removed;
    size_t kept;
    size_t failed;
    char first_error[SHIMMY_UNINSTALL_ERROR_MAX];
} ShimmyUninstallResult;

/** Shortcut and icon locations a plan reads. NULL fields are resolved from the OS at plan time. */
typedef struct {
    ShimmyPathEnv path_env;
    const char *windows_desktop_dir;  /* Folder holding Desktop .lnk files. */
    const char *windows_programs_dir; /* Start Menu Programs folder. */
} ShimmyUninstallEnv;

/** Names a choice the way the dialog and the listing show it. */
const char *shimmy_uninstall_choice_name(ShimmyUninstallChoice choice);

/** Builds the plan. Answers false with the cause in err when the install folder is refused. */
bool shimmy_uninstall_plan(const ShimmyGameDescriptor *desc,
                           const ShimmyPaths *paths,
                           ShimmyUninstallChoice choice,
                           const ShimmyUninstallEnv *env,
                           ShimmyUninstallPlan *out,
                           char *err,
                           size_t err_cap);

/** Writes the plan as readable lines ("Remove  <path>", "Keep    <path>"). Answers the length. */
size_t shimmy_uninstall_format_plan(const ShimmyUninstallPlan *plan, char *out, size_t out_cap);

/** Carries out the plan. Every item is tried, so one failure never strands the rest. Answers true
 * when nothing failed. */
bool shimmy_uninstall_execute(const ShimmyUninstallPlan *plan, ShimmyUninstallResult *result);

/** Parsed command line. */
typedef struct {
    bool uninstall;
    bool silent;
    bool choice_given;
    ShimmyUninstallChoice choice;
    char install_dir[SHIMMY_PATHS_MAX];
} ShimmyUninstallArgs;

/** Parses argv. Answers false with the cause in err for an unknown flag, a missing value, both
 * choices at once, or --silent without a choice. args->uninstall is false when --uninstall is absent. */
bool shimmy_uninstall_parse_args(int argc, char **argv, ShimmyUninstallArgs *args, char *err, size_t err_cap);

/** Runs the uninstaller when argv holds --uninstall: the dialog, or silent mode. Answers -1 when argv
 * does not ask for an uninstall, 0 on success or cancel, 1 on failure, 2 on a bad command line. */
int shimmy_uninstall_main(const ShimmyGameDescriptor *desc, int argc, char **argv);

/* Shows the uninstall dialog for an already resolved install. Answers 0 on success or cancel. */
int shimmy_uninstall_run_gui(const ShimmyGameDescriptor *desc, const ShimmyPaths *paths);

#endif
