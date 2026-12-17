/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_WIZARD_H
#define SHIMMY_WIZARD_H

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

typedef enum {
    SHIMMY_STEP_SELECT_MEDIA = 0,
    SHIMMY_STEP_DESTINATION = 1,
    SHIMMY_STEP_READY = 2,
    SHIMMY_STEP_INSTALLING = 3,
    SHIMMY_STEP_FINISH = 4,
    SHIMMY_STEP_COUNT = 5
} ShimmyWizardStep;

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

    uint8_t *extracted_icon_rgba;
    int extracted_icon_w;
    int extracted_icon_h;

    /* Multi-media list, used when desc->multi_media is true. media_valid is media_count > 0 and
     * media_path mirrors the last item added. edition_key stays empty: the install is single-root. */
    ShimmyMediaItem media_items[SHIMMY_MAX_MEDIA_ITEMS];
    size_t media_count;
    bool media_error; /* The last add was refused and media_status holds the cause. */
} ShimmyWizardState;

void shimmy_wizard_init(ShimmyWizardState *state, const ShimmyGameDescriptor *desc);
void shimmy_wizard_destroy(ShimmyWizardState *state);

const char *shimmy_wizard_step_title(ShimmyWizardStep step);
/* Writes "<title> has been successfully installed." on a successful Finish and answers true.
 * Any other screen writes an empty string and answers false. Steps carry no subtitle. */
bool shimmy_wizard_success_text(const ShimmyWizardState *state, char *out, size_t out_cap);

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
