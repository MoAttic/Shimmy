/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_MANIFEST_H
#define SHIMMY_MANIFEST_H

/* The install manifest.
 *
 * One install-manifest.json sits at the root of every desktop install. It records what the setup
 * wrote: the game, its version, the install mode and the program files (the executable, its icons,
 * version.txt and portable.txt). An update replaces those files and nothing else.
 *
 * Game data and player data are not in it. The game owns its data, and no install, update or
 * reinstall creates, modifies or deletes a file under user/ or the descriptor's preserved paths.
 *
 * The manifest is written through a temporary file and a rename, so a failure leaves the earlier
 * one intact. The file is JSON:
 *   {"manifest_format":2,"game_id":"...","version":"...","portable":false,
 *    "binary":["game","version.txt"]}
 * A file of any other format is refused. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SHIMMY_MANIFEST_FILE "install-manifest.json"
#define SHIMMY_MANIFEST_FORMAT 2
#define SHIMMY_MANIFEST_ID_MAX 128
#define SHIMMY_MANIFEST_VERSION_MAX 128

/** The parsed contents of one install manifest. */
typedef struct {
    uint32_t format;
    char game_id[SHIMMY_MANIFEST_ID_MAX];
    char version[SHIMMY_MANIFEST_VERSION_MAX];
    bool portable;
    char **binary_files; /* Program files relative to the install root, sorted. */
    size_t binary_count;
} ShimmyManifest;

/** The outcome of reading an install manifest. */
typedef enum {
    SHIMMY_MANIFEST_LOADED = 0,
    SHIMMY_MANIFEST_MISSING = 1, /* No manifest file. The manifest is left empty. */
    SHIMMY_MANIFEST_INVALID = 2  /* Unreadable, corrupt or of another format. err holds the cause. */
} ShimmyManifestLoad;

/** Makes an empty manifest of the current format. */
void shimmy_manifest_init(ShimmyManifest *m);
/** Frees the file list and empties the manifest. */
void shimmy_manifest_free(ShimmyManifest *m);

/** Reads root/install-manifest.json into m, replacing its content. */
ShimmyManifestLoad shimmy_manifest_load(const char *root, ShimmyManifest *m, char *err, size_t err_cap);

/** Writes the manifest through root/install-manifest.json.tmp and a rename. Same input, same bytes. */
bool shimmy_manifest_save(const char *root, const ShimmyManifest *m, char *err, size_t err_cap);

/** Serializes m. The caller frees the answer with free(). NULL when out of memory. */
char *shimmy_manifest_to_json(const ShimmyManifest *m, size_t *out_len);

/** Replaces the program file list. Entries are copied, sorted and de-duplicated. */
bool shimmy_manifest_set_binary_files(ShimmyManifest *m, const char *const *files, size_t count);

#ifdef __cplusplus
}
#endif

#endif
