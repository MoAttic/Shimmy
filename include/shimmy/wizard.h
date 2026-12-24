/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_WIZARD_H
#define SHIMMY_WIZARD_H

#include "shimmy/manifest.h"
#include "shimmy/shimmy.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SHIMMY_PATH_MAX 1024
#define SHIMMY_MAX_MEDIA_ITEMS 16

/* One validated entry of a multi-media set. */
typedef struct {
    char path[SHIMMY_PATH_MAX];
    char edition_key[SHIMMY_EDITION_KEY_MAX];
    char edition_label[SHIMMY_EDITION_LABEL_MAX];
} ShimmyMediaItem;

/* The five steps: Welcome with Browse, Parsing with the live log, Install Options, the install
 * itself, then Complete with Launch. */
typedef enum {
    SHIMMY_STEP_WELCOME = 0,
    SHIMMY_STEP_PARSING = 1,
    SHIMMY_STEP_OPTIONS = 2,
    SHIMMY_STEP_INSTALL = 3,
    SHIMMY_STEP_COMPLETE = 4,
    SHIMMY_STEP_COUNT = 5
} ShimmyWizardStep;

/* Parsing inspects each ROM in four phases: load, find headers, match version, map blobs. */
#define SHIMMY_PARSE_PHASES 4
#define SHIMMY_PARSE_LOG_MAX (SHIMMY_MAX_MEDIA_ITEMS * SHIMMY_PARSE_PHASES)
#define SHIMMY_PARSE_LINE_MAX 192

/* One live log entry. rom is the zero based index of the ROM it belongs to. */
typedef struct {
    size_t rom;
    char text[SHIMMY_PARSE_LINE_MAX];
} ShimmyParseLogEntry;

/* What the editions list offers for one edition: Add when it is not installed, else Remove. */
typedef enum {
    SHIMMY_EDITION_ADD = 0,
    SHIMMY_EDITION_REMOVE = 1
} ShimmyEditionAction;

/* One row of the installed editions list. */
typedef struct {
    char key[SHIMMY_EDITION_KEY_MAX];
    char label[SHIMMY_EDITION_LABEL_MAX];
    bool installed;
    bool compatible;        /* Installed at the current pack_schema_version. */
    bool supplied;          /* Media for it is in the list now. */
    bool remove_requested;  /* The install removes it. Only an installed edition can be marked. */
    ShimmyEditionAction action;
    char media_sha256[SHIMMY_SHA256_HEX_LEN + 1];
} ShimmyInstalledEdition;

typedef struct {
    const ShimmyGameDescriptor *desc;
    ShimmyWizardStep step;

    char media_path[SHIMMY_PATH_MAX];
    bool media_valid;
    char edition_key[SHIMMY_EDITION_KEY_MAX];
    char edition_label[SHIMMY_EDITION_LABEL_MAX];
    char media_status[256];

    char install_dir[SHIMMY_PATH_MAX];
    bool portable_mode;
    /* In place first run: desc->first_run_dir is the target. The install folder and shortcut
     * options are skipped, Parsing leads straight to the extract and shortcuts are never made. */
    bool in_place;
    bool create_desktop_shortcut;
    bool create_menu_shortcut;
    bool launch_on_finish;

    char installed_version[128];
    ShimmyVersionSummary version_summary;

    int progress_percent;
    char progress_stage[256];
    bool install_running;
    bool install_succeeded;
    char error_message[512];

    char installed_binary_path[SHIMMY_PATH_MAX];
    char installed_icon_path[SHIMMY_PATH_MAX];

    /* Multi-media list, used when desc->multi_media is true. media_valid is media_count > 0 and
     * media_path mirrors the last item added. edition_key stays empty: the install is single-root. */
    ShimmyMediaItem media_items[SHIMMY_MAX_MEDIA_ITEMS];
    size_t media_count;
    bool media_error; /* The last add was refused and media_status holds the cause. */

    /* Parsing state. parse_phases[i] counts the finished phases of ROM i. The log keeps entries in
     * the order they ran. parse_log_scroll counts lines scrolled up from the newest. */
    ShimmyParseLogEntry parse_log[SHIMMY_PARSE_LOG_MAX];
    size_t parse_log_count;
    int parse_phases[SHIMMY_MAX_MEDIA_ITEMS];
    bool parse_complete;
    int parse_log_scroll;

    /* Install manifest view, rebuilt by shimmy_wizard_refresh_installed from
     * <install_dir>/install-manifest.json and the media list. */
    bool manifest_found;
    bool manifest_invalid;               /* The file exists but cannot be read. */
    ShimmyInstalledEdition editions[SHIMMY_MAX_MEDIA_ITEMS];
    size_t edition_count;
    ShimmyLifecycle lifecycle;           /* The transition the next install makes. */
    ShimmyLifecycle applied_lifecycle;   /* The transition the last install made. */
    bool code_only;                      /* Same pack_schema_version and no media: no ROM needed. */
    bool clean_reinstall;                /* Replace every pack. Saves in user/ are still kept. */
    char notice[768];                    /* Warnings before an install: an older edition cannot run. */
    char save_notice[640];               /* After an install: where saves live, and a Portable switch. */
} ShimmyWizardState;

void shimmy_wizard_init(ShimmyWizardState *state, const ShimmyGameDescriptor *desc);
void shimmy_wizard_destroy(ShimmyWizardState *state);

const char *shimmy_wizard_step_title(ShimmyWizardStep step);
/* Writes "<title> has been successfully installed." on a successful Finish and answers true.
 * Any other screen writes an empty string and answers false. Steps carry no subtitle. */
bool shimmy_wizard_success_text(const ShimmyWizardState *state, char *out, size_t out_cap);

/* Tells the wizard that the player typed into media_path. The earlier check no longer counts, so Next
 * waits for shimmy_wizard_set_media. */
void shimmy_wizard_media_edited(ShimmyWizardState *state);

bool shimmy_wizard_set_media(ShimmyWizardState *state, const char *media_path);

/* Validates media_path and appends it to the multi-media list. Answers false and leaves the list
 * as it was for invalid media, a duplicate (same edition key, else same normalized path) or a full
 * list, with the cause in media_status. */
bool shimmy_wizard_add_media(ShimmyWizardState *state, const char *media_path);

/* Removes the item at index. Answers false for an index out of range. */
bool shimmy_wizard_remove_media(ShimmyWizardState *state, size_t index);

/* Empties the multi-media list and the single media selection. */
void shimmy_wizard_clear_media(ShimmyWizardState *state);

/* The path a picker chose: add_media for a multi-media descriptor, else set_media. */
bool shimmy_wizard_choose_media(ShimmyWizardState *state, const char *media_path);

/* Writes one list row: "<edition label>: <file name>", or the file name alone without a label. */
void shimmy_wizard_media_row_text(const ShimmyMediaItem *item, char *out, size_t out_cap);
void shimmy_wizard_set_destination(ShimmyWizardState *state, const char *install_dir);
void shimmy_wizard_refresh_version(ShimmyWizardState *state);

/* Reads the install manifest of install_dir and rebuilds the editions list, the lifecycle, code_only
 * and notice. shimmy_wizard_refresh_version calls it, so every media or folder change keeps them
 * current. Removal marks and clean_reinstall are kept. */
void shimmy_wizard_refresh_installed(ShimmyWizardState *state);

/* Marks an installed edition for removal by the next install, or clears the mark. Answers false for
 * an edition that is not installed. */
bool shimmy_wizard_set_edition_removal(ShimmyWizardState *state, const char *key, bool remove);

/* Clean Reinstall: the next install replaces every pack and keeps only user/. */
void shimmy_wizard_set_clean_reinstall(ShimmyWizardState *state, bool clean);

/* Answers true when the install may run with no media: every installed pack matches the game's
 * pack_schema_version. */
bool shimmy_wizard_code_only_available(const ShimmyWizardState *state);

/* Answers the row for key, or NULL. */
const ShimmyInstalledEdition *shimmy_wizard_find_edition(const ShimmyWizardState *state, const char *key);

/* The ROMs Parsing covers: the multi-media list, else the one chosen media. */
size_t shimmy_wizard_rom_count(const ShimmyWizardState *state);

/* Writes the file name of ROM index, or an empty string for an index out of range. */
void shimmy_wizard_rom_name(const ShimmyWizardState *state, size_t index, char *out, size_t out_cap);

/* Empties the parse log and the progress of every ROM. */
void shimmy_wizard_parse_reset(ShimmyWizardState *state);

/* Runs the next phase of the next unfinished ROM and logs one entry for it. Answers false when
 * every ROM is done. The last phase sets parse_complete. */
bool shimmy_wizard_parse_step(ShimmyWizardState *state);

/* Runs every remaining phase. on_progress gets the overall percent and the entry just logged after
 * each phase. Answers true when Parsing is complete. */
bool shimmy_wizard_parse_run(ShimmyWizardState *state, ShimmyProgressFn on_progress, void *progress_userdata);

/* The one overall percent across every ROM: finished phases over four phases per ROM. */
int shimmy_wizard_parse_percent(const ShimmyWizardState *state);

/* Counts the log entries of one ROM. */
size_t shimmy_wizard_rom_log_count(const ShimmyWizardState *state, size_t rom);

/* Writes the entries of one ROM, one per line. Answers the bytes written. */
size_t shimmy_wizard_rom_log_text(const ShimmyWizardState *state, size_t rom, char *out, size_t out_cap);

/* Writes every entry in run order, one per line, for the log textarea. Answers the bytes written. */
size_t shimmy_wizard_parse_log_text(const ShimmyWizardState *state, char *out, size_t out_cap);

/* Scrolls the log by lines, positive toward older entries. Clamped to the log. */
void shimmy_wizard_parse_scroll(ShimmyWizardState *state, int lines);

/* The label of the Next button on the current step: Next, Install, Launch or Finish. */
const char *shimmy_wizard_next_label(const ShimmyWizardState *state);

bool shimmy_wizard_can_go_back(const ShimmyWizardState *state);
bool shimmy_wizard_can_go_next(const ShimmyWizardState *state);
bool shimmy_wizard_go_back(ShimmyWizardState *state);
bool shimmy_wizard_go_next(ShimmyWizardState *state);

/* Executes the full install pipeline (stage -> extract -> safe in-place copy ->
 * install clean binary -> icon -> version.txt -> argument-free shortcuts). */
bool shimmy_wizard_execute_install(ShimmyWizardState *state,
                                   ShimmyProgressFn on_progress,
                                   void *progress_userdata);

/* Launches the installed standalone clean game binary. */
bool shimmy_wizard_launch_installed_game(ShimmyWizardState *state);

/* Answers the support link the current screen shows, or NULL. Only a successful Finish shows one. */
const char *shimmy_wizard_support_link(const ShimmyWizardState *state);

/* Opens a web link in the system browser. Answers true when the browser was asked to open it. */
typedef bool (*ShimmyOpenUrlFn)(const char *url, void *ctx);

/* Opens the support link through open_url when the current screen shows one.
 * Answers false when no link shows or open_url fails. */
bool shimmy_wizard_open_support_link(const ShimmyWizardState *state, ShimmyOpenUrlFn open_url, void *ctx);

#ifdef __cplusplus
}
#endif

#endif
