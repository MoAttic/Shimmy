/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_FIRSTRUN_H
#define SHIMMY_FIRSTRUN_H

/* Generic first run extraction.
 *
 * A game calls shimmy_firstrun_ensure before it boots. The call answers with a folder the game
 * can boot from, extracting the game media first when the extracted assets are missing.
 *
 * Target root: shimmy_paths_resolve picks it. A portable.txt beside the binary makes the
 * executable folder the root. Otherwise the root is the per-user data folder (AppData or XDG),
 * and RECOMPLAUNCHER_DATA or an explicit user_dir_override moves it.
 *
 * Order when assets are missing (opts->ready answers false):
 *  1. opts->media_path, an explicit media file.
 *  2. The environment variable named by opts->media_env.
 *  3. A scan of the root and opts->extra_scan_dirs for the first file, in name order, that matches
 *     desc->media_filter and passes desc->validate_media. A portable root is the executable folder,
 *     so a disc dropped beside the binary is found. A standard install never scans the binary folder.
 *  4. The in place first run wizard when a display exists.
 * Extraction stages beside the target and swaps the finished folder in as packs/<edition_key>, so a
 * failed run never damages an earlier install and a replaced pack leaves no old file behind.
 * install-manifest.json (see shimmy/manifest.h) records the pack. A pack at the build's
 * pack_schema_version that opts->ready accepts boots straight in with no wizard. A schema bump or
 * a missing pack extracts again or opens the wizard. user/ is never touched. A root with no
 * manifest is judged by opts->ready alone. */

#include "shimmy/paths.h"
#include "shimmy/shimmy.h"

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Answers true when root holds usable extracted assets and writes the folder to boot from into
 * ready_dir. The game decides what usable means. */
typedef bool (*ShimmyFirstRunReadyFn)(const char *root, char *ready_dir, size_t ready_cap, void *userdata);

/* Runs the wizard for desc. Answers the process exit code. NULL uses shimmy_run_gui. */
typedef int (*ShimmyFirstRunGuiFn)(const ShimmyGameDescriptor *desc);

typedef enum {
    SHIMMY_FIRSTRUN_DISPLAY_AUTO = 0, /* DISPLAY or WAYLAND_DISPLAY on Linux, always on Windows */
    SHIMMY_FIRSTRUN_DISPLAY_YES = 1,
    SHIMMY_FIRSTRUN_DISPLAY_NO = 2
} ShimmyFirstRunDisplay;

typedef struct {
    const char *install_dir;       /* Folder holding the binary. NULL uses the running binary. */
    const char *user_dir_override; /* Command line user folder, or NULL. */
    const ShimmyPathEnv *env;      /* NULL uses the process environment. */
    const char *media_path;        /* Explicit media file, or NULL. */
    const char *media_env;         /* Name of an environment variable holding a media file, or NULL. */
    bool media_force;              /* Extract opts->media_path even when assets are ready. */
    const char *const *extra_scan_dirs;
    size_t extra_scan_dir_count;
    ShimmyFirstRunReadyFn ready;   /* Required. */
    void *ready_userdata;
    ShimmyFirstRunDisplay display;
    ShimmyFirstRunGuiFn gui_runner;
} ShimmyFirstRunOptions;

typedef enum {
    SHIMMY_FIRSTRUN_READY = 0,     /* Assets were already extracted. */
    SHIMMY_FIRSTRUN_EXTRACTED = 1, /* Media was found and extracted. */
    SHIMMY_FIRSTRUN_WIZARD = 2,    /* The wizard extracted the assets. result.launch says whether to boot. */
    SHIMMY_FIRSTRUN_NO_MEDIA = 3,  /* No media found, no display or the wizard could not open. */
    SHIMMY_FIRSTRUN_CANCELLED = 4, /* The wizard opened and closed without extracting. */
    SHIMMY_FIRSTRUN_ERROR = 5      /* result.err holds the cause. */
} ShimmyFirstRunStatus;

typedef struct {
    ShimmyFirstRunStatus status;
    ShimmyPaths paths;                  /* What shimmy_paths_resolve answered. */
    char root[SHIMMY_PATHS_MAX];        /* The extraction root. */
    char ready_dir[SHIMMY_PATHS_MAX];   /* The folder to boot from, set for READY, EXTRACTED and WIZARD. */
    char source[SHIMMY_PATHS_MAX];      /* The media file extracted, when known. */
    bool launch;                        /* True when the game should boot now. */
    char err[512];
} ShimmyFirstRunResult;

/* Answers true when a display exists for the wizard. */
bool shimmy_firstrun_has_display(void);

/* Answers the root a first run extracts into: install_dir for a portable install, else user_dir. */
const char *shimmy_firstrun_root(const ShimmyPaths *paths);

/* Makes sure extracted assets exist. Answers result->status. */
ShimmyFirstRunStatus shimmy_firstrun_ensure(const ShimmyGameDescriptor *desc,
                                            const ShimmyFirstRunOptions *opts,
                                            ShimmyFirstRunResult *result);

#ifdef __cplusplus
}
#endif

#endif
