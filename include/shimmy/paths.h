/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_PATHS_H
#define SHIMMY_PATHS_H

/* Install mode and path resolution.
 *
 * Shimmy supports two install modes and resolves every writable path from the mode:
 *
 *  STANDARD  Guided setup. The wizard installs the game, writes OS shortcuts and version.txt,
 *            upgrades in place and offers the uninstaller. User data lives in the per-user OS
 *            data folder, crash reports in the per-user state folder.
 *
 *  PORTABLE  The wizard writes portable.txt in the chosen install folder. This marker
 *            beside the game binary selects this mode. Every writable file stays inside the
 *            user/ folder beside the binary. Nothing is written to the OS profile, no shortcut
 *            is made and no elevation is ever asked for.
 *
 * The mode is read from the file system only. An external launcher (RECOMPLAUNCHER_DATA) or an
 * explicit user_dir only moves the user root and never changes the mode. */

#include "shimmy/shimmy.h"

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SHIMMY_PORTABLE_MARKER "portable.txt"
#define SHIMMY_PORTABLE_USER_DIR "user"
#define SHIMMY_CRASH_DIR_NAME "crashes"
#define SHIMMY_PATHS_MAX 1024

/** How an install keeps its files. */
typedef enum {
    SHIMMY_INSTALL_STANDARD = 0,
    SHIMMY_INSTALL_PORTABLE = 1
} ShimmyInstallMode;

/** The OS locations a resolver reads. Each field may be NULL or empty when the OS has no value.
 * shimmy_paths_env_current fills it from the running process. Tests fill it by hand. */
typedef struct {
    const char *home;            /* Linux HOME */
    const char *xdg_data_home;   /* Linux XDG_DATA_HOME */
    const char *xdg_state_home;  /* Linux XDG_STATE_HOME */
    const char *local_app_data;  /* Windows LOCALAPPDATA */
    const char *launcher_data;   /* RECOMPLAUNCHER_DATA, the launcher owned user root */
    const char *launcher;        /* RECOMPLAUNCHER, "1" when an external launcher runs the game */
} ShimmyPathEnv;

/** Which rule chose user_dir. */
typedef enum {
    SHIMMY_USER_ROOT_STANDARD = 0, /* Per-user OS data folder. */
    SHIMMY_USER_ROOT_PORTABLE = 1, /* user/ beside the binary, selected by portable.txt. */
    SHIMMY_USER_ROOT_LAUNCHER = 2, /* RECOMPLAUNCHER_DATA. */
    SHIMMY_USER_ROOT_OVERRIDE = 3  /* Explicit command line user_dir. */
} ShimmyUserRootSource;

/** Every folder an install reads and writes. */
typedef struct {
    ShimmyInstallMode mode;
    char install_dir[SHIMMY_PATHS_MAX]; /* Folder holding the game binary. */
    char user_dir[SHIMMY_PATHS_MAX];    /* Saves, settings and mods the game writes. */
    char crash_dir[SHIMMY_PATHS_MAX];   /* Pending crash records and crash bundles. */
    ShimmyUserRootSource source;        /* The rule that chose user_dir. */
} ShimmyPaths;

/** Answers true when value names an external launcher: set, not empty and not "0". */
bool shimmy_launcher_managed_value(const char *value);

/** Answers true when env.launcher names an external launcher. NULL env answers false. */
bool shimmy_launcher_managed_with(const ShimmyPathEnv *env);

/** Answers true when the process runs under an external launcher (RECOMPLAUNCHER).
 * Games skip their built in update check when this answers true. */
bool shimmy_launcher_managed(void);

/** Answers the display name of a mode: "Standard" or "Portable". */
const char *shimmy_install_mode_name(ShimmyInstallMode mode);

/** Answers PORTABLE when install_dir holds portable.txt, else STANDARD. */
ShimmyInstallMode shimmy_paths_detect_mode(const char *install_dir);

/** Fills env from the running process. The strings stay owned by the process environment. */
void shimmy_paths_env_current(ShimmyPathEnv *env);

/** Resolves every path for the game whose binary sits in install_dir.
 *  PORTABLE: user_dir = <install_dir>/user, crash_dir = <install_dir>/user/crashes.
 *  STANDARD on Linux: user_dir = <XDG_DATA_HOME or HOME/.local/share>/<id>,
 *                     crash_dir = <XDG_STATE_HOME or HOME/.local/state>/<id>/crashes.
 *  STANDARD on Windows: user_dir = <LOCALAPPDATA>\<id>, crash_dir = <LOCALAPPDATA>\<id>\crashes.
 * Creates no folder. Answers false with the cause in err when a location cannot be resolved. */
bool shimmy_paths_resolve_with(const ShimmyGameDescriptor *desc,
                               const char *install_dir,
                               const ShimmyPathEnv *env,
                               ShimmyPaths *out,
                               char *err,
                               size_t err_cap);

/** Like shimmy_paths_resolve_with, with the user root chosen in this order:
 *  1. user_dir_override when not empty (the command line choice),
 *  2. env->launcher_data when not empty,
 *  3. portable.txt beside the binary,
 *  4. the platform standard or XDG folders.
 * Trailing separators are stripped from rules 1 and 2. crash_dir is <user_dir>/crashes for
 * rules 1 and 2. shimmy_paths_resolve_with is this call with no override. */
bool shimmy_paths_resolve_user_with(const ShimmyGameDescriptor *desc,
                                    const char *install_dir,
                                    const char *user_dir_override,
                                    const ShimmyPathEnv *env,
                                    ShimmyPaths *out,
                                    char *err,
                                    size_t err_cap);

/** Resolves user paths for the running binary with the process environment and an optional
 * command line user_dir override. */
bool shimmy_paths_resolve_user(const ShimmyGameDescriptor *desc,
                               const char *user_dir_override,
                               ShimmyPaths *out,
                               char *err,
                               size_t err_cap);

/** Resolves paths for the running binary with the process environment. */
bool shimmy_paths_resolve(const ShimmyGameDescriptor *desc, ShimmyPaths *out, char *err, size_t err_cap);

/** Writes the folder holding the running executable. */
bool shimmy_paths_binary_dir(char *out, size_t out_cap);

/** Writes the full path of the running executable. */
bool shimmy_paths_binary_path(char *out, size_t out_cap);

/** Creates user_dir and crash_dir when missing. */
bool shimmy_paths_ensure(const ShimmyPaths *paths, char *err, size_t err_cap);

/** Writes the portable.txt marker into dir. The wizard calls this for Portable installs. */
bool shimmy_paths_write_portable_marker(const char *dir, char *err, size_t err_cap);

#ifdef __cplusplus
}
#endif

#endif
