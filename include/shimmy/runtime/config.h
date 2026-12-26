/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_RUNTIME_CONFIG_H
#define SHIMMY_RUNTIME_CONFIG_H
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif
/** Value kind of one setting in the schema. */
typedef enum { SHIMMY_BOOL, SHIMMY_INT, SHIMMY_FLOAT, SHIMMY_STRING } ShimmyType;

/** Bytes of a string setting, the terminator included. */
enum { SHIMMY_SETTING_STRING_BYTES = 256 };

/** One named setting with its kind and current value. */
typedef struct {
    const char *name;
    ShimmyType type;

    union {
        bool boolean;
        int integer;
        float number;
        char string[SHIMMY_SETTING_STRING_BYTES];
    } value;
} ShimmySetting;

/** Loads settings from a stream. Caller supplies the schema and defaults. Names are unique identifiers.
 * Load applies known keys together, preserving missing defaults.
 * Streams use key=value lines and the current numeric locale. */
bool shimmy_config_load(FILE *file, ShimmySetting *settings, size_t count);
/** Writes every setting to a stream as one key=value line. */
bool shimmy_config_save(FILE *file, const ShimmySetting *settings, size_t count);

/** Path forms of load and save. Save writes path.tmp, flushes, then renames over path, so a
 * reload of the page (WASMFS OPFS under shimmy_files_persist_mount) never sees a torn file.
 * Load of a missing file returns false and leaves the settings alone. */
bool shimmy_config_load_path(const char *path, ShimmySetting *settings, size_t count);
/** Saves the settings to a file through a temporary file. */
bool shimmy_config_save_path(const char *path, const ShimmySetting *settings, size_t count);
#ifdef __cplusplus
}
#endif
#endif
