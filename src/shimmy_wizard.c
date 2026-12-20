/* SPDX-License-Identifier: MIT */
#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "shimmy/wizard.h"
#include "shimmy/desktop.h"
#include "shimmy/paths.h"
#include "shimmy/uninstall.h"
#include "shimmy_wizard_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

void shimmy_wizard_init(ShimmyWizardState *state, const ShimmyGameDescriptor *desc)
{
    if (!state)
        return;
    memset(state, 0, sizeof *state);
    state->desc = desc;
    state->step = SHIMMY_STEP_WELCOME;
    state->create_desktop_shortcut = true;
    state->create_menu_shortcut = true;
    state->launch_on_finish = true;

    if (desc && desc->first_run_dir && desc->first_run_dir[0]) {
        /* In place first run: the target is fixed, shortcuts are never made and the portable marker
         * follows the folder, not a checkbox. */
        state->in_place = true;
        state->create_desktop_shortcut = false;
        state->create_menu_shortcut = false;
        snprintf(state->install_dir, sizeof state->install_dir, "%s", desc->first_run_dir);
        state->portable_mode = shimmy_paths_detect_mode(state->install_dir) == SHIMMY_INSTALL_PORTABLE;
    } else if (desc && desc->id) {
        shimmy_desktop_default_install_dir(desc->id, state->install_dir, sizeof state->install_dir);
    }

    shimmy_wizard_refresh_version(state);
}

void shimmy_wizard_destroy(ShimmyWizardState *state)
{
    (void)state;
}

const char *shimmy_wizard_step_title(ShimmyWizardStep step)
{
    switch (step) {
    case SHIMMY_STEP_WELCOME:
        return "Welcome";
    case SHIMMY_STEP_PARSING:
        return "Parsing";
    case SHIMMY_STEP_OPTIONS:
        return "Install Options";
    case SHIMMY_STEP_INSTALL:
        return "Installing";
    case SHIMMY_STEP_COMPLETE:
        return "Complete";
    default:
        return "";
    }
}

bool shimmy_wizard_success_text(const ShimmyWizardState *state, char *out, size_t out_cap)
{
    if (!out || out_cap == 0)
        return false;
    out[0] = '\0';
    if (!state || state->step != SHIMMY_STEP_COMPLETE || !state->install_succeeded)
        return false;
    snprintf(out, out_cap, state->in_place ? "%s has been extracted and is ready to play."
                                           : "%s has been successfully installed.",
             shimmy_display_title(state->desc));
    return true;
}

void shimmy_wizard_refresh_version(ShimmyWizardState *state)
{
    if (!state || !state->desc)
        return;
    state->installed_version[0] = '\0';
    if (state->install_dir[0]) {
        shimmy_detect_installed_version(state->desc,
                                        state->install_dir,
                                        state->edition_key[0] ? state->edition_key : NULL,
                                        state->installed_version,
                                        sizeof state->installed_version);
    }
    state->version_summary = shimmy_compare_versions(
        state->installed_version[0] ? state->installed_version : NULL,
        state->desc->version);
}

bool shimmy_wizard_set_media(ShimmyWizardState *state, const char *media_path)
{
    if (!state || !state->desc)
        return false;

    state->media_valid = false;
    state->edition_key[0] = '\0';
    state->edition_label[0] = '\0';
    state->media_status[0] = '\0';

    if (!media_path || !media_path[0]) {
        state->media_path[0] = '\0';
        snprintf(state->media_status, sizeof state->media_status, "No media selected.");
        shimmy_wizard_refresh_version(state);
        return false;
    }

    /* The typed field passes its own buffer back in, which snprintf must not copy onto itself. */
    if (media_path != state->media_path)
        snprintf(state->media_path, sizeof state->media_path, "%s", media_path);

    if (state->desc->validate_media) {
        char err[256] = {0};
        bool ok = state->desc->validate_media(media_path,
                                              state->edition_key,
                                              sizeof state->edition_key,
                                              state->edition_label,
                                              sizeof state->edition_label,
                                              err,
                                              sizeof err,
                                              state->desc->userdata);
        if (!ok) {
            snprintf(state->media_status, sizeof state->media_status, "%s",
                     err[0] ? err : "Selected media could not be validated.");
            shimmy_wizard_refresh_version(state);
            return false;
        }
        if (state->edition_key[0] && !state->edition_label[0]) {
            const ShimmyEdition *ed = shimmy_find_edition(state->desc, state->edition_key);
            if (ed && ed->label)
                snprintf(state->edition_label, sizeof state->edition_label, "%s", ed->label);
        }
    }

    state->media_valid = true;
    if (state->edition_label[0]) {
        snprintf(state->media_status, sizeof state->media_status, "Verified: %s", state->edition_label);
    } else {
        snprintf(state->media_status, sizeof state->media_status, "Media verified.");
    }

    shimmy_wizard_refresh_version(state);
    return true;
}

/* Lexical form used to compare two media paths: forward slashes, no empty, "." or ".." segments,
 * no trailing slash, and lowercase on Windows where paths ignore case. */
static void normalize_media_path(const char *in, char *out, size_t cap)
{
    if (!out || cap == 0)
        return;
    out[0] = '\0';
    if (!in)
        return;
    size_t seg_start[SHIMMY_PATH_MAX / 2];
    bool seg_up[SHIMMY_PATH_MAX / 2];
    size_t depth = 0;
    size_t n = 0;
    bool absolute = (in[0] == '/' || in[0] == '\\');
    if (absolute && cap > 1)
        out[n++] = '/';
    const char *p = in;
    while (*p) {
        while (*p == '/' || *p == '\\')
            p++;
        const char *s = p;
        while (*p && *p != '/' && *p != '\\')
            p++;
        size_t len = (size_t)(p - s);
        if (len == 0 || (len == 1 && s[0] == '.'))
            continue;
        bool up = (len == 2 && s[0] == '.' && s[1] == '.');
        if (up && depth > 0 && !seg_up[depth - 1]) {
            n = seg_start[--depth];
            continue;
        }
        size_t start = n;
        if (depth > 0 || (!absolute && start > 0)) {
            if (n + 1 >= cap)
                break;
            out[n++] = '/';
        }
        if (n + len >= cap)
            break;
        memcpy(out + n, s, len);
        n += len;
        if (depth < sizeof seg_start / sizeof seg_start[0]) {
            seg_up[depth] = up;
            seg_start[depth++] = start;
        }
    }
    out[n] = '\0';
#if defined(_WIN32)
    for (size_t i = 0; i < n; ++i)
        if (out[i] >= 'A' && out[i] <= 'Z')
            out[i] = (char)(out[i] - 'A' + 'a');
#endif
}

static bool media_is_duplicate(const ShimmyWizardState *state, const ShimmyMediaItem *item)
{
    char want[SHIMMY_PATH_MAX];
    char have[SHIMMY_PATH_MAX];
    normalize_media_path(item->path, want, sizeof want);
    for (size_t i = 0; i < state->media_count; ++i) {
        const ShimmyMediaItem *it = &state->media_items[i];
        if (item->edition_key[0] && strcmp(it->edition_key, item->edition_key) == 0)
            return true;
        normalize_media_path(it->path, have, sizeof have);
        if (strcmp(have, want) == 0)
            return true;
    }
    return false;
}

static void media_list_status(ShimmyWizardState *state)
{
    state->media_valid = state->media_count > 0;
    state->media_error = false;
    if (state->media_count == 0) {
        state->media_path[0] = '\0';
        snprintf(state->media_status, sizeof state->media_status, "No media selected.");
        return;
    }
    snprintf(state->media_path, sizeof state->media_path, "%s",
             state->media_items[state->media_count - 1].path);
    snprintf(state->media_status, sizeof state->media_status, "%zu media item%s verified.",
             state->media_count, state->media_count == 1 ? "" : "s");
}

static void media_refused(ShimmyWizardState *state, const char *cause)
{
    state->media_error = true;
    snprintf(state->media_status, sizeof state->media_status, "%s", cause);
}

bool shimmy_wizard_add_media(ShimmyWizardState *state, const char *media_path)
{
    if (!state || !state->desc)
        return false;
    if (!media_path || !media_path[0]) {
        media_refused(state, "No media selected.");
        return false;
    }
    if (state->media_count >= SHIMMY_MAX_MEDIA_ITEMS) {
        media_refused(state, "The media list is full.");
        return false;
    }

    ShimmyMediaItem item;
    memset(&item, 0, sizeof item);
    int pn = snprintf(item.path, sizeof item.path, "%s", media_path);
    if (pn <= 0 || (size_t)pn >= sizeof item.path) {
        media_refused(state, "The media path is too long.");
        return false;
    }
    if (state->desc->validate_media) {
        char err[256] = {0};
        if (!state->desc->validate_media(media_path,
                                         item.edition_key,
                                         sizeof item.edition_key,
                                         item.edition_label,
                                         sizeof item.edition_label,
                                         err,
                                         sizeof err,
                                         state->desc->userdata)) {
            media_refused(state, err[0] ? err : "Selected media could not be validated.");
            return false;
        }
        if (item.edition_key[0] && !item.edition_label[0]) {
            const ShimmyEdition *ed = shimmy_find_edition(state->desc, item.edition_key);
            if (ed && ed->label)
                snprintf(item.edition_label, sizeof item.edition_label, "%s", ed->label);
        }
    }
    if (media_is_duplicate(state, &item)) {
        media_refused(state, "That media is already in the list.");
        return false;
    }

    state->media_items[state->media_count++] = item;
    media_list_status(state);
    shimmy_wizard_refresh_version(state);
    return true;
}

bool shimmy_wizard_remove_media(ShimmyWizardState *state, size_t index)
{
    if (!state || index >= state->media_count)
        return false;
    memmove(&state->media_items[index], &state->media_items[index + 1],
            (state->media_count - index - 1) * sizeof state->media_items[0]);
    state->media_count--;
    memset(&state->media_items[state->media_count], 0, sizeof state->media_items[0]);
    media_list_status(state);
    shimmy_wizard_refresh_version(state);
    return true;
}

void shimmy_wizard_clear_media(ShimmyWizardState *state)
{
    if (!state)
        return;
    memset(state->media_items, 0, sizeof state->media_items);
    state->media_count = 0;
    state->edition_key[0] = '\0';
    state->edition_label[0] = '\0';
    media_list_status(state);
    shimmy_wizard_refresh_version(state);
}

bool shimmy_wizard_choose_media(ShimmyWizardState *state, const char *media_path)
{
    if (!state || !state->desc)
        return false;
    if (state->desc->multi_media)
        return shimmy_wizard_add_media(state, media_path);
    return shimmy_wizard_set_media(state, media_path);
}

void shimmy_wizard_media_row_text(const ShimmyMediaItem *item, char *out, size_t out_cap)
{
    if (!out || out_cap == 0)
        return;
    out[0] = '\0';
    if (!item)
        return;
    const char *name = item->path;
    for (const char *p = item->path; *p; ++p)
        if (*p == '/' || *p == '\\')
            name = p + 1;
    if (item->edition_label[0])
        snprintf(out, out_cap, "%s: %s", item->edition_label, name);
    else
        snprintf(out, out_cap, "%s", name);
}

void shimmy_wizard_set_destination(ShimmyWizardState *state, const char *install_dir)
{
    if (!state || state->in_place)
        return;
    if (install_dir && install_dir[0])
        snprintf(state->install_dir, sizeof state->install_dir, "%s", install_dir);
    else
        state->install_dir[0] = '\0';
    shimmy_wizard_refresh_version(state);
}

bool shimmy_wizard_can_go_back(const ShimmyWizardState *state)
{
    if (!state)
        return false;
    return state->step == SHIMMY_STEP_PARSING || state->step == SHIMMY_STEP_OPTIONS;
}

size_t shimmy_wizard_rom_count(const ShimmyWizardState *state)
{
    if (!state)
        return 0;
    if (state->desc && state->desc->multi_media)
        return state->media_count;
    return (state->media_valid && state->media_path[0]) ? 1 : 0;
}

static const char *rom_path(const ShimmyWizardState *state, size_t index)
{
    if (index >= shimmy_wizard_rom_count(state))
        return NULL;
    if (state->desc && state->desc->multi_media)
        return state->media_items[index].path;
    return state->media_path;
}

void shimmy_wizard_rom_name(const ShimmyWizardState *state, size_t index, char *out, size_t out_cap)
{
    if (!out || out_cap == 0)
        return;
    out[0] = '\0';
    const char *path = rom_path(state, index);
    if (!path)
        return;
    const char *name = path;
    for (const char *p = path; *p; ++p)
        if (*p == '/' || *p == '\\')
            name = p + 1;
    snprintf(out, out_cap, "%s", name);
}

void shimmy_wizard_parse_reset(ShimmyWizardState *state)
{
    if (!state)
        return;
    memset(state->parse_log, 0, sizeof state->parse_log);
    memset(state->parse_phases, 0, sizeof state->parse_phases);
    state->parse_log_count = 0;
    state->parse_complete = false;
    state->parse_log_scroll = 0;
}

static void parse_log_add(ShimmyWizardState *state, size_t rom, const char *name, const char *phase,
                          const char *detail)
{
    if (state->parse_log_count >= SHIMMY_PARSE_LOG_MAX)
        return;
    ShimmyParseLogEntry *e = &state->parse_log[state->parse_log_count++];
    e->rom = rom;
    snprintf(e->text, sizeof e->text, "%s: %s (%s)", name, phase, detail);
}

/* Bytes of the ROM file, or -1 when it cannot be opened. */
static long rom_file_size(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return -1;
    long size = -1;
    if (fseek(f, 0, SEEK_END) == 0)
        size = ftell(f);
    fclose(f);
    return size;
}

bool shimmy_wizard_parse_step(ShimmyWizardState *state)
{
    if (!state)
        return false;
    size_t roms = shimmy_wizard_rom_count(state);
    if (roms > SHIMMY_MAX_MEDIA_ITEMS)
        roms = SHIMMY_MAX_MEDIA_ITEMS;
    size_t rom = 0;
    while (rom < roms && state->parse_phases[rom] >= SHIMMY_PARSE_PHASES)
        ++rom;
    if (rom >= roms) {
        state->parse_complete = roms > 0;
        return false;
    }

    char name[SHIMMY_PATH_MAX];
    shimmy_wizard_rom_name(state, rom, name, sizeof name);
    const char *path = rom_path(state, rom);
    const char *key = (state->desc && state->desc->multi_media) ? state->media_items[rom].edition_key
                                                                 : state->edition_key;
    const char *label = (state->desc && state->desc->multi_media) ? state->media_items[rom].edition_label
                                                                   : state->edition_label;
    char detail[128];
    switch (state->parse_phases[rom]) {
    case 0: {
        long size = path ? rom_file_size(path) : -1;
        if (size >= 0)
            snprintf(detail, sizeof detail, "%ld bytes", size);
        else
            snprintf(detail, sizeof detail, "ready");
        parse_log_add(state, rom, name, "Loading ROM", detail);
        break;
    }
    case 1:
        parse_log_add(state, rom, name, "Finding headers", key[0] ? key : "single edition");
        break;
    case 2:
        parse_log_add(state, rom, name, "Matching version",
                      label[0] ? label : (state->desc && state->desc->version ? state->desc->version : "current"));
        break;
    default:
        snprintf(detail, sizeof detail, "%s assets",
                 state->desc && state->desc->title ? state->desc->title : "game");
        parse_log_add(state, rom, name, "Mapping blobs", detail);
        break;
    }
    state->parse_phases[rom]++;

    bool all_done = true;
    for (size_t i = 0; i < roms; ++i)
        if (state->parse_phases[i] < SHIMMY_PARSE_PHASES)
            all_done = false;
    state->parse_complete = all_done;
    return true;
}

int shimmy_wizard_parse_percent(const ShimmyWizardState *state)
{
    if (!state)
        return 0;
    size_t roms = shimmy_wizard_rom_count(state);
    if (roms > SHIMMY_MAX_MEDIA_ITEMS)
        roms = SHIMMY_MAX_MEDIA_ITEMS;
    if (roms == 0)
        return 0;
    size_t done = 0;
    for (size_t i = 0; i < roms; ++i)
        done += (size_t)state->parse_phases[i];
    return (int)(done * 100 / (roms * SHIMMY_PARSE_PHASES));
}

bool shimmy_wizard_parse_run(ShimmyWizardState *state, ShimmyProgressFn on_progress, void *progress_userdata)
{
    if (!state)
        return false;
    while (shimmy_wizard_parse_step(state)) {
        if (on_progress)
            on_progress(shimmy_wizard_parse_percent(state), state->parse_log[state->parse_log_count - 1].text,
                        progress_userdata);
    }
    return state->parse_complete;
}

size_t shimmy_wizard_rom_log_count(const ShimmyWizardState *state, size_t rom)
{
    if (!state)
        return 0;
    size_t n = 0;
    for (size_t i = 0; i < state->parse_log_count; ++i)
        if (state->parse_log[i].rom == rom)
            ++n;
    return n;
}

static size_t log_text(const ShimmyWizardState *state, bool one_rom, size_t rom, char *out, size_t out_cap)
{
    if (!out || out_cap == 0)
        return 0;
    out[0] = '\0';
    if (!state)
        return 0;
    size_t used = 0;
    for (size_t i = 0; i < state->parse_log_count; ++i) {
        if (one_rom && state->parse_log[i].rom != rom)
            continue;
        int n = snprintf(out + used, out_cap - used, "%s\n", state->parse_log[i].text);
        if (n < 0 || (size_t)n >= out_cap - used)
            break;
        used += (size_t)n;
    }
    return used;
}

size_t shimmy_wizard_rom_log_text(const ShimmyWizardState *state, size_t rom, char *out, size_t out_cap)
{
    return log_text(state, true, rom, out, out_cap);
}

size_t shimmy_wizard_parse_log_text(const ShimmyWizardState *state, char *out, size_t out_cap)
{
    return log_text(state, false, 0, out, out_cap);
}

void shimmy_wizard_parse_scroll(ShimmyWizardState *state, int lines)
{
    if (!state)
        return;
    int max = state->parse_log_count > 0 ? (int)state->parse_log_count - 1 : 0;
    int next = state->parse_log_scroll + lines;
    state->parse_log_scroll = next < 0 ? 0 : (next > max ? max : next);
}

const char *shimmy_wizard_next_label(const ShimmyWizardState *state)
{
    if (!state)
        return "Next";
    switch (state->step) {
    case SHIMMY_STEP_PARSING:
        return state->in_place ? "Extract" : "Next";
    case SHIMMY_STEP_OPTIONS:
        return "Install";
    case SHIMMY_STEP_COMPLETE:
        return (state->install_succeeded && state->launch_on_finish) ? "Launch" : "Finish";
    default:
        return "Next";
    }
}

bool shimmy_wizard_can_go_next(const ShimmyWizardState *state)
{
    if (!state)
        return false;
    switch (state->step) {
    case SHIMMY_STEP_WELCOME:
        return state->media_valid;
    case SHIMMY_STEP_PARSING:
        return state->parse_complete;
    case SHIMMY_STEP_OPTIONS:
        return state->media_valid && state->install_dir[0] != '\0';
    case SHIMMY_STEP_INSTALL:
        return false;
    case SHIMMY_STEP_COMPLETE:
        return true;
    default:
        return false;
    }
}

bool shimmy_wizard_go_back(ShimmyWizardState *state)
{
    if (!shimmy_wizard_can_go_back(state))
        return false;
    state->step = (ShimmyWizardStep)((int)state->step - 1);
    if (state->step == SHIMMY_STEP_WELCOME)
        shimmy_wizard_parse_reset(state);
    return true;
}

bool shimmy_wizard_go_next(ShimmyWizardState *state)
{
    if (!shimmy_wizard_can_go_next(state))
        return false;
    if (state->step < SHIMMY_STEP_COMPLETE) {
        state->step = (ShimmyWizardStep)((int)state->step + 1);
        /* An in place first run has no options page: Parsing leads straight to the extract. */
        if (state->in_place && state->step == SHIMMY_STEP_OPTIONS)
            state->step = SHIMMY_STEP_INSTALL;
        if (state->step == SHIMMY_STEP_PARSING)
            shimmy_wizard_parse_reset(state);
        if (state->step == SHIMMY_STEP_OPTIONS)
            shimmy_wizard_refresh_version(state);
    }
    return true;
}

typedef struct {
    ShimmyWizardState *state;
    ShimmyProgressFn cb;
    void *userdata;
    int extract_base; /* Overall percent where the current extractor's 0 lands. */
    int extract_span; /* Overall percent the current extractor's 0..100 covers. */
} WizardProgressBridge;

static void report_progress(WizardProgressBridge *bridge, int percent, const char *stage)
{
    if (percent < 0)
        percent = 0;
    if (percent > 100)
        percent = 100;
    bridge->state->progress_percent = percent;
    snprintf(bridge->state->progress_stage, sizeof bridge->state->progress_stage,
             "%s", stage ? stage : "");
    if (bridge->cb)
        bridge->cb(percent, bridge->state->progress_stage, bridge->userdata);
}

static void extract_progress_forward(int percent, const char *stage, void *userdata)
{
    WizardProgressBridge *bridge = (WizardProgressBridge *)userdata;
    if (!bridge)
        return;
    /* Map extractor 0..100 into its share of overall 10..70. */
    if (percent < 0)
        percent = 0;
    if (percent > 100)
        percent = 100;
    int mapped = bridge->extract_base + (percent * bridge->extract_span) / 100;
    report_progress(bridge, mapped, stage && stage[0] ? stage : "Extracting game assets...");
}

/* Extracts the selected media into stage_dir. extract_media_set takes the whole set in one call.
 * Otherwise a multi-media list calls extract_media once per item, staging an edition item of an
 * edition table into stage_dir/<edition_key>, and a single selection calls it once as before. */
static bool extract_assets(ShimmyWizardState *state,
                           const char *stage_dir,
                           const char *effective_edition,
                           WizardProgressBridge *bridge,
                           char *err,
                           size_t err_cap)
{
    const ShimmyGameDescriptor *desc = state->desc;
    const char *paths[SHIMMY_MAX_MEDIA_ITEMS];
    size_t count = 0;
    if (desc->multi_media) {
        for (; count < state->media_count && count < SHIMMY_MAX_MEDIA_ITEMS; ++count)
            paths[count] = state->media_items[count].path;
    } else {
        paths[count++] = state->media_path;
    }

    if (desc->extract_media_set)
        return desc->extract_media_set(paths, count, stage_dir, extract_progress_forward, bridge,
                                       err, err_cap, desc->userdata);

    if (!desc->multi_media)
        return desc->extract_media(state->media_path, stage_dir, effective_edition,
                                   extract_progress_forward, bridge, err, err_cap, desc->userdata);

    bool has_editions = desc->editions && desc->edition_count > 0;
    for (size_t i = 0; i < count; ++i) {
        const ShimmyMediaItem *item = &state->media_items[i];
        const char *edition = (has_editions && item->edition_key[0]) ? item->edition_key : NULL;
        char item_stage[SHIMMY_PATH_MAX];
        int n = edition ? snprintf(item_stage, sizeof item_stage, "%s/%s", stage_dir, edition)
                        : snprintf(item_stage, sizeof item_stage, "%s", stage_dir);
        if (n <= 0 || (size_t)n >= sizeof item_stage) {
            snprintf(err, err_cap, "staging path too long for %s", item->path);
            return false;
        }
        if (edition && !shimmy_desktop_mkdir_p(item_stage, err, err_cap))
            return false;
        bridge->extract_base = 10 + (int)((i * 60) / count);
        bridge->extract_span = (int)(((i + 1) * 60) / count) - (int)((i * 60) / count);
        if (!desc->extract_media(item->path, item_stage, edition, extract_progress_forward, bridge,
                                 err, err_cap, desc->userdata))
            return false;
    }
    return true;
}

bool shimmy_wizard_execute_install(ShimmyWizardState *state,
                                   ShimmyProgressFn on_progress,
                                   void *progress_userdata)
{
    if (!state || !state->desc)
        return false;

    const ShimmyGameDescriptor *desc = state->desc;
    state->step = SHIMMY_STEP_INSTALL;
    state->install_running = true;
    state->install_succeeded = false;
    state->error_message[0] = '\0';
    state->progress_percent = 0;
    state->progress_stage[0] = '\0';

    WizardProgressBridge bridge = {state, on_progress, progress_userdata, 10, 60};

    if (!state->media_valid || !state->install_dir[0]) {
        snprintf(state->error_message, sizeof state->error_message,
                 "Valid media and destination folder are required.");
        state->install_running = false;
        state->step = SHIMMY_STEP_COMPLETE;
        return false;
    }

    char err[256] = {0};
    report_progress(&bridge, 5, "Preparing install directory...");
    if (!shimmy_desktop_mkdir_p(state->install_dir, err, sizeof err)) {
        snprintf(state->error_message, sizeof state->error_message,
                 "Failed to create install folder: %s", err);
        state->install_running = false;
        state->step = SHIMMY_STEP_COMPLETE;
        return false;
    }

    /* Build unique staging folder inside install_dir so moves/copies stay on the same filesystem. */
    char stage_dir[SHIMMY_PATH_MAX];
#if defined(_WIN32)
    unsigned long pid = (unsigned long)GetCurrentProcessId();
#else
    unsigned long pid = (unsigned long)getpid();
#endif
    int sn = snprintf(stage_dir, sizeof stage_dir, "%s/.shimmy-stage-%lu", state->install_dir, pid);
    if (sn <= 0 || (size_t)sn >= sizeof stage_dir ||
        !shimmy_desktop_mkdir_p(stage_dir, err, sizeof err)) {
        snprintf(state->error_message, sizeof state->error_message,
                 "Failed to create staging folder: %s", err[0] ? err : "path too long");
        state->install_running = false;
        state->step = SHIMMY_STEP_COMPLETE;
        return false;
    }

    /* A multi-media install is single-root, so only a single-media install has an edition. */
    const char *effective_edition =
        (!desc->multi_media && desc->editions && desc->edition_count > 0 && state->edition_key[0])
            ? state->edition_key
            : NULL;

    char asset_target[SHIMMY_PATH_MAX];
    if (effective_edition) {
        int an = snprintf(asset_target, sizeof asset_target, "%s/%s", state->install_dir, effective_edition);
        if (an <= 0 || (size_t)an >= sizeof asset_target) {
            shimmy_desktop_uninstall(stage_dir, NULL, 0, true, NULL, 0);
            snprintf(state->error_message, sizeof state->error_message, "Edition destination path too long.");
            state->install_running = false;
            state->step = SHIMMY_STEP_COMPLETE;
            return false;
        }
    } else {
        snprintf(asset_target, sizeof asset_target, "%s", state->install_dir);
    }

    if (desc->extract_media_set || desc->extract_media) {
        report_progress(&bridge, 10, "Extracting game assets...");
        if (!extract_assets(state, stage_dir, effective_edition, &bridge, err, sizeof err)) {
            shimmy_desktop_uninstall(stage_dir, NULL, 0, true, NULL, 0);
            snprintf(state->error_message, sizeof state->error_message,
                     "Asset extraction failed: %s", err[0] ? err : "unknown error");
            state->install_running = false;
            state->step = SHIMMY_STEP_COMPLETE;
            return false;
        }
    }

    report_progress(&bridge, 75, "Applying files while preserving user data...");
    if (!shimmy_desktop_install_staged(stage_dir,
                                       asset_target,
                                       desc->preserved_user_paths,
                                       desc->preserved_user_path_count,
                                       err,
                                       sizeof err)) {
        shimmy_desktop_uninstall(stage_dir, NULL, 0, true, NULL, 0);
        snprintf(state->error_message, sizeof state->error_message,
                 "Failed to copy extracted files: %s", err[0] ? err : "unknown error");
        state->install_running = false;
        state->step = SHIMMY_STEP_COMPLETE;
        return false;
    }

    shimmy_desktop_uninstall(stage_dir, NULL, 0, true, NULL, 0);

    report_progress(&bridge, 82, "Installing standalone game binary...");
    if (desc->install_binary && !state->in_place) {
        if (!desc->install_binary(desc, state->install_dir, effective_edition,
                                  err, sizeof err, desc->userdata)) {
            snprintf(state->error_message, sizeof state->error_message,
                     "Failed to install game binary: %s", err[0] ? err : "unknown error");
            state->install_running = false;
            state->step = SHIMMY_STEP_COMPLETE;
            return false;
        }
    }

    if (state->in_place) {
        /* The running binary is already in place. */
        if (!shimmy_paths_binary_path(state->installed_binary_path, sizeof state->installed_binary_path))
            shimmy_desktop_clean_binary_path(desc, state->install_dir, state->installed_binary_path,
                                             sizeof state->installed_binary_path);
    } else {
        shimmy_desktop_clean_binary_path(desc, state->install_dir, state->installed_binary_path,
                                         sizeof state->installed_binary_path);
    }

    /* Save the embedded game_icon_png as <id>.png for the uninstaller
     * sidebar and the Linux .desktop. A Windows .lnk needs an .ico (Explorer shows a blank page
     * for a PNG), so Windows writes <id>.ico beside it and the shortcut points at the .ico. */
#if defined(_WIN32)
    const bool icon_as_ico = true;
#else
    const bool icon_as_ico = false;
#endif
    if (!state->in_place)
        shimmy_desktop_save_install_icons(state->install_dir, desc->id,
                                          desc->game_icon_png, desc->game_icon_png_size,
                                          icon_as_ico,
                                          state->installed_icon_path, sizeof state->installed_icon_path,
                                          NULL, 0);

    report_progress(&bridge, 90, "Writing version marker...");
    if (desc->version && desc->version[0]) {
        if (!shimmy_write_version_file(state->install_dir, effective_edition, desc->version,
                                       err, sizeof err)) {
            snprintf(state->error_message, sizeof state->error_message,
                     "Failed to write version.txt: %s", err[0] ? err : "unknown error");
            state->install_running = false;
            state->step = SHIMMY_STEP_COMPLETE;
            return false;
        }
    }

    if (state->portable_mode) {
        report_progress(&bridge, 95, "Writing portable marker...");
        if (!shimmy_paths_write_portable_marker(state->install_dir, err, sizeof err)) {
            snprintf(state->error_message, sizeof state->error_message,
                     "Failed to write portable.txt: %s", err[0] ? err : "unknown error");
            state->install_running = false;
            state->step = SHIMMY_STEP_COMPLETE;
            return false;
        }
    } else if (state->create_desktop_shortcut || state->create_menu_shortcut) {
        report_progress(&bridge, 95, "Registering shortcuts...");
        bool shortcuts_ok = true;
        if (desc->register_shortcuts) {
            shortcuts_ok = desc->register_shortcuts(desc,
                                                    state->install_dir,
                                                    state->installed_binary_path,
                                                    state->installed_icon_path,
                                                    state->create_desktop_shortcut,
                                                    state->create_menu_shortcut,
                                                    err,
                                                    sizeof err,
                                                    desc->userdata);
        } else {
            shortcuts_ok = shimmy_desktop_register_shortcuts(desc,
                                                             state->install_dir,
                                                             state->installed_binary_path,
                                                             state->installed_icon_path,
                                                             state->create_desktop_shortcut,
                                                             state->create_menu_shortcut,
                                                             err,
                                                             sizeof err);
        }
        if (!shortcuts_ok) {
            snprintf(state->error_message, sizeof state->error_message,
                     "Failed to register shortcuts: %s", err[0] ? err : "unknown error");
            state->install_running = false;
            state->step = SHIMMY_STEP_COMPLETE;
            return false;
        }
    }

    report_progress(&bridge, 100, "Installation complete.");
    state->install_running = false;
    state->install_succeeded = true;
    shimmy_wizard_refresh_version(state);
    state->step = SHIMMY_STEP_COMPLETE;
    return true;
}

const char *shimmy_wizard_support_link(const ShimmyWizardState *state)
{
    if (!state || state->step != SHIMMY_STEP_COMPLETE || !state->install_succeeded)
        return NULL;
    return shimmy_support_url(state->desc);
}

bool shimmy_wizard_open_support_link(const ShimmyWizardState *state, ShimmyOpenUrlFn open_url, void *ctx)
{
    const char *url = shimmy_wizard_support_link(state);
    if (!url || !open_url)
        return false;
    return open_url(url, ctx);
}

#if defined(SHIMMY_HAS_GUI)
static int default_run_gui(const ShimmyGameDescriptor *desc)
{
    return shimmy_run_gui(desc);
}
#else
static int default_run_gui(const ShimmyGameDescriptor *desc)
{
    (void)desc;
    fprintf(stderr, "installer: this build has no desktop GUI. Rebuild Shimmy with SHIMMY_BUILD_GUI=ON.\n");
    return 1;
}
#endif

static ShimmyRunGuiFn g_run_gui = NULL;

void shimmy_installer_set_gui_runner(ShimmyRunGuiFn run_gui)
{
    g_run_gui = run_gui;
}

static bool is_uninstall_flag(const char *a)
{
    return a && (strcmp(a, "--uninstall") == 0 || strcmp(a, "--keep-user-data") == 0 ||
                 strcmp(a, "--remove-everything") == 0 || strcmp(a, "--silent") == 0);
}

int shimmy_installer_main(const ShimmyGameDescriptor *desc, int argc, char **argv)
{
    if (!desc) {
        fprintf(stderr, "installer: missing game descriptor\n");
        return 2;
    }
    bool uninstall = false;
    bool explicit_uninstall = false;
    for (int i = 1; i < argc && argv; ++i) {
        if (!argv[i])
            continue;
        if (strcmp(argv[i], "--version") == 0) {
            printf("%s installer %s\n", shimmy_display_title(desc), desc->version ? desc->version : "");
            return 0;
        }
        if (strcmp(argv[i], "--uninstall") == 0)
            explicit_uninstall = true;
        if (is_uninstall_flag(argv[i]))
            uninstall = true;
    }
    if (!uninstall)
        return (g_run_gui ? g_run_gui : default_run_gui)(desc);
    if (explicit_uninstall)
        return shimmy_uninstall_main(desc, argc, argv);

    /* A silent or choice flag alone still means uninstall, so --uninstall is implied. */
    char **with_flag = (char **)calloc((size_t)argc + 2u, sizeof *with_flag);
    if (!with_flag) {
        fprintf(stderr, "installer: out of memory\n");
        return 1;
    }
    char flag[] = "--uninstall";
    with_flag[0] = (argc > 0 && argv[0]) ? argv[0] : flag;
    with_flag[1] = flag;
    for (int i = 1; i < argc; ++i)
        with_flag[i + 1] = argv[i];
    int rc = shimmy_uninstall_main(desc, argc + 1, with_flag);
    free(with_flag);
    return rc;
}

bool shimmy_wizard_launch_installed_game(ShimmyWizardState *state)
{
    if (!state || !state->desc || !state->install_succeeded || !state->installed_binary_path[0])
        return false;
    char err[256] = {0};
    if (state->desc->launch_game) {
        if (!state->desc->launch_game(state->desc,
                                      state->install_dir,
                                      state->installed_binary_path,
                                      err,
                                      sizeof err,
                                      state->desc->userdata)) {
            snprintf(state->error_message, sizeof state->error_message, "%s",
                     err[0] ? err : "Failed to launch game.");
            return false;
        }
        return true;
    }
    if (!shimmy_desktop_launch_binary(state->installed_binary_path, state->install_dir,
                                      err, sizeof err)) {
        snprintf(state->error_message, sizeof state->error_message, "%s",
                 err[0] ? err : "Failed to launch game.");
        return false;
    }
    return true;
}
