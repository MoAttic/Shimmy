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
 *  PORTABLE  Manual archive. The player extracts the archive anywhere. A file named portable.txt
 *            beside the game binary selects this mode. Every writable file stays inside the
 *            user/ folder beside the binary. Nothing is written to the OS profile, no shortcut
 *            is made and no elevation is ever asked for.
 *
 * The mode is read from the file system only. No environment variable selects it. */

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

typedef enum {
    SHIMMY_INSTALL_STANDARD = 0,
    SHIMMY_INSTALL_PORTABLE = 1
} ShimmyInstallMode;

/* The OS locations a resolver reads. Each field may be NULL or empty when the OS has no value.
 * shimmy_paths_env_current fills it from the running process. Tests fill it by hand. */
typedef struct {
    const char *home;            /* Linux HOME */
    const char *xdg_data_home;   /* Linux XDG_DATA_HOME */
    const char *xdg_state_home;  /* Linux XDG_STATE_HOME */
    const char *local_app_data;  /* Windows LOCALAPPDATA */
} ShimmyPathEnv;

typedef struct {
    ShimmyInstallMode mode;
    char install_dir[SHIMMY_PATHS_MAX]; /* Folder holding the game binary. */
    char user_dir[SHIMMY_PATHS_MAX];    /* Saves, settings and mods the game writes. */
    char crash_dir[SHIMMY_PATHS_MAX];   /* Pending crash records and crash bundles. */
} ShimmyPaths;

/* Answers the display name of a mode: "Standard" or "Portable". */
const char *shimmy_install_mode_name(ShimmyInstallMode mode);

/* Answers PORTABLE when install_dir holds portable.txt, else STANDARD. */
ShimmyInstallMode shimmy_paths_detect_mode(const char *install_dir);

/* Fills env from the running process. The strings stay owned by the process environment. */
void shimmy_paths_env_current(ShimmyPathEnv *env);

/* Resolves every path for the game whose binary sits in install_dir.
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

/* Resolves paths for the running binary with the process environment. */
bool shimmy_paths_resolve(const ShimmyGameDescriptor *desc, ShimmyPaths *out, char *err, size_t err_cap);

/* Writes the folder holding the running executable. */
bool shimmy_paths_binary_dir(char *out, size_t out_cap);

/* Writes the full path of the running executable. */
bool shimmy_paths_binary_path(char *out, size_t out_cap);

/* Creates user_dir and crash_dir when missing. */
bool shimmy_paths_ensure(const ShimmyPaths *paths, char *err, size_t err_cap);

/* Writes the portable.txt marker into dir. Archive packagers call this once per portable build. */
bool shimmy_paths_write_portable_marker(const char *dir, char *err, size_t err_cap);

#ifdef __cplusplus
}
#endif

#endif
