/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_WIZARD_H
#define SHIMMY_WIZARD_H

#include "shimmy/shimmy.h"

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SHIMMY_PATH_MAX 1024
#define SHIMMY_WIZARD_VERSION_MAX 128
#define SHIMMY_WIZARD_STAGE_MAX 256
#define SHIMMY_WIZARD_ERROR_MAX 512
#define SHIMMY_WIZARD_NOTICE_MAX 640

/** The four steps: Welcome, Install Options, the install itself, then Complete with Launch. */
typedef enum {
    SHIMMY_STEP_WELCOME = 0,
    SHIMMY_STEP_OPTIONS = 1,
    SHIMMY_STEP_INSTALL = 2,
    SHIMMY_STEP_COMPLETE = 3,
    SHIMMY_STEP_COUNT = 4
} ShimmyWizardStep;

/** The whole state of one setup wizard run. */
typedef struct {
    const ShimmyGameDescriptor *desc;
    ShimmyWizardStep step;

    char install_dir[SHIMMY_PATH_MAX];
    bool portable_mode;
    bool create_desktop_shortcut;
    bool create_menu_shortcut;
    bool launch_on_finish;

    char installed_version[SHIMMY_WIZARD_VERSION_MAX];
    ShimmyVersionSummary version_summary;
    /* The processor the program now in install_dir is built for (shimmy_program_arch), NULL without one. */
    const char *installed_arch;

    int progress_percent;
    char progress_stage[SHIMMY_WIZARD_STAGE_MAX];
    bool install_running;
    bool install_succeeded;
    char error_message[SHIMMY_WIZARD_ERROR_MAX];
    char save_notice[SHIMMY_WIZARD_NOTICE_MAX]; /* After an install: where saves live, and a Portable switch. */

    char installed_binary_path[SHIMMY_PATH_MAX];
    char installed_icon_path[SHIMMY_PATH_MAX];
} ShimmyWizardState;

void shimmy_wizard_init(ShimmyWizardState *state, const ShimmyGameDescriptor *desc);
void shimmy_wizard_destroy(ShimmyWizardState *state);

const char *shimmy_wizard_step_title(ShimmyWizardStep step);

/** Writes the one sentence of the Welcome step, which names the game and its version. */
void shimmy_wizard_welcome_text(const ShimmyWizardState *state, char *out, size_t out_cap);

/** Writes "<title> has been successfully installed." on a successful Finish and answers true.
 * Any other screen writes an empty string and answers false. Steps carry no subtitle. */
bool shimmy_wizard_success_text(const ShimmyWizardState *state, char *out, size_t out_cap);

/** The two lines of the Install Options version banner: what the install does, then the versions. An install over a
 * program built for another processor says the switch, "Switch from 64-bit to 32-bit:", in place of a reinstall and
 * after any other change. */
void shimmy_wizard_version_lines(const ShimmyWizardState *state, char *what, size_t what_cap, char *versions,
                                 size_t versions_cap);

void shimmy_wizard_set_destination(ShimmyWizardState *state, const char *install_dir);

/** Reads version.txt of install_dir and compares it with the version this setup installs. */
void shimmy_wizard_refresh_version(ShimmyWizardState *state);

/** The label of the Next button on the current step: Next, Install, Launch or Finish. */
const char *shimmy_wizard_next_label(const ShimmyWizardState *state);

bool shimmy_wizard_can_go_back(const ShimmyWizardState *state);
bool shimmy_wizard_can_go_next(const ShimmyWizardState *state);
bool shimmy_wizard_go_back(ShimmyWizardState *state);
bool shimmy_wizard_go_next(ShimmyWizardState *state);

/** Runs the install: game binary, icons, version.txt, portable marker or shortcuts, then the install
 * manifest. A folder whose manifest this build cannot read is refused before anything is written.
 * user/ is never touched. */
bool shimmy_wizard_execute_install(ShimmyWizardState *state,
                                   ShimmyProgressFn on_progress,
                                   void *progress_userdata);

/** Launches the installed standalone clean game binary. */
bool shimmy_wizard_launch_installed_game(ShimmyWizardState *state);

/** Answers the support link the current screen shows, or NULL. Only a successful Finish shows one. */
const char *shimmy_wizard_support_link(const ShimmyWizardState *state);

/* Opens a web link in the system browser. Answers true when the browser was asked to open it. */
typedef bool (*ShimmyOpenUrlFn)(const char *url, void *ctx);

/** Opens the support link through open_url when the current screen shows one.
 * Answers false when no link shows or open_url fails. */
bool shimmy_wizard_open_support_link(const ShimmyWizardState *state, ShimmyOpenUrlFn open_url, void *ctx);

#ifdef __cplusplus
}
#endif

#endif
