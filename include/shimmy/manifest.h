/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_MANIFEST_H
#define SHIMMY_MANIFEST_H

/* The install manifest.
 *
 * One install-manifest.json sits at the root of every install: the Installer folder, the Portable
 * Archive folder and the Android app data folder all share this contract. The root is split into
 * three strict storage buckets:
 *
 *  (a) BINARY AND METADATA. The game executable, its icons, version.txt, portable.txt and
 *      install-manifest.json. An update replaces these and nothing else.
 *  (b) EXTRACTED PACKS. packs/<edition_key>/ holds what was extracted from the player's media.
 *      Each pack is tracked with its edition_key, the media_sha256, the pack_schema_version and
 *      the exact list of files it owns, so a replaced or removed pack leaves zero zombie files.
 *  (c) SACRED USER DATA. user/ and the descriptor's preserved paths: saves, memory cards,
 *      Controller Paks, settings and mods. No install, update, reinstall, edition change or
 *      Clean Reinstall ever creates, modifies or deletes a file here.
 *
 * Every pack change swaps a finished folder in and writes the manifest through a temporary file
 * and a rename, so a failure at any point leaves the earlier install intact.
 *
 * The file is JSON:
 *   {"manifest_format":1,"game_id":"...","version":"...","portable":false,
 *    "binary":["game","version.txt"],
 *    "packs":[{"edition_key":"us","media_sha256":"...","pack_schema_version":2,
 *              "owned_files":["packs/us/a.bin"]}]}
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SHIMMY_MANIFEST_FILE "install-manifest.json"
#define SHIMMY_MANIFEST_FORMAT 1
#define SHIMMY_PACKS_DIR "packs"
#define SHIMMY_USER_DIR "user"
#define SHIMMY_MANIFEST_MAX_PACKS 16
#define SHIMMY_MANIFEST_KEY_MAX 64
#define SHIMMY_SHA256_HEX_LEN 64
/* The pack key of a game with no edition table. */
#define SHIMMY_DEFAULT_PACK_KEY "default"

typedef struct {
    char edition_key[SHIMMY_MANIFEST_KEY_MAX];
    char media_sha256[SHIMMY_SHA256_HEX_LEN + 1]; /* Lowercase hex, or empty when unknown. */
    uint32_t pack_schema_version;
    char **owned_files; /* Paths relative to the install root, forward slashes, sorted. */
    size_t owned_count;
} ShimmyManifestPack;

typedef struct {
    uint32_t format;
    char game_id[128];
    char version[128];
    bool portable;
    char **binary_files; /* Bucket (a) files relative to the install root. */
    size_t binary_count;
    ShimmyManifestPack packs[SHIMMY_MANIFEST_MAX_PACKS];
    size_t pack_count;
} ShimmyManifest;

typedef enum {
    SHIMMY_MANIFEST_LOADED = 0,
    SHIMMY_MANIFEST_MISSING = 1, /* No manifest file. The manifest is left empty. */
    SHIMMY_MANIFEST_INVALID = 2  /* Unreadable, corrupt or from a newer format. err holds the cause. */
} ShimmyManifestLoad;

/* The lifecycle transitions an install can make. */
typedef enum {
    SHIMMY_LIFECYCLE_FRESH = 0,        /* 0 -> 1 or 0 -> N: nothing installed yet. */
    SHIMMY_LIFECYCLE_CODE_ONLY = 1,    /* Same pack_schema_version, no media: replace the binary only. */
    SHIMMY_LIFECYCLE_SCHEMA_BUMP = 2,  /* An installed pack has an older pack_schema_version. */
    SHIMMY_LIFECYCLE_REINSTALL = 3,    /* Every supplied edition is installed already. */
    SHIMMY_LIFECYCLE_ADD_EDITION = 4   /* 1 -> 2: a supplied edition is new, the others stay. */
} ShimmyLifecycle;

void shimmy_manifest_init(ShimmyManifest *m);
void shimmy_manifest_free(ShimmyManifest *m);

/* Reads root/install-manifest.json into m, replacing its content. */
ShimmyManifestLoad shimmy_manifest_load(const char *root, ShimmyManifest *m, char *err, size_t err_cap);

/* Writes the manifest through root/install-manifest.json.tmp and a rename. Same input, same bytes. */
bool shimmy_manifest_save(const char *root, const ShimmyManifest *m, char *err, size_t err_cap);

/* Serializes m. The caller frees the answer with free(). NULL when out of memory. */
char *shimmy_manifest_to_json(const ShimmyManifest *m, size_t *out_len);

/* Replaces the bucket (a) list. Entries are copied, sorted and de-duplicated. */
bool shimmy_manifest_set_binary_files(ShimmyManifest *m, const char *const *files, size_t count);

ShimmyManifestPack *shimmy_manifest_find_pack(ShimmyManifest *m, const char *edition_key);
const ShimmyManifestPack *shimmy_manifest_find_pack_const(const ShimmyManifest *m, const char *edition_key);

/* Counts installed packs whose pack_schema_version equals schema, or differs from it. */
size_t shimmy_manifest_count_compatible(const ShimmyManifest *m, uint32_t schema);
size_t shimmy_manifest_count_incompatible(const ShimmyManifest *m, uint32_t schema);

/* Answers the lifecycle transition for supplying keys (key_count may be 0) against m at schema.
 * m may be empty. */
ShimmyLifecycle shimmy_manifest_classify(const ShimmyManifest *m,
                                         const char *const *keys,
                                         size_t key_count,
                                         uint32_t schema);

/* Answers true for a safe pack key: letters, digits, '-', '_' and '.', not starting with '.'. */
bool shimmy_manifest_key_valid(const char *key);

/* Writes root/packs/<key>. */
bool shimmy_manifest_pack_dir(const char *root, const char *key, char *out, size_t out_cap);

/* Answers true when rel names bucket (c): user, anything under user/, or one of the preserved
 * paths (exact or prefix match). */
bool shimmy_manifest_path_is_sacred(const char *rel, const char *const *preserved, size_t preserved_count);

/* Replaces pack key with the files of stage_dir and saves the manifest, both atomically.
 * The finished folder swaps in beside the old one, the old files go only after the manifest is
 * written, and a failure restores the earlier pack. Nothing outside packs/<key> is touched. */
bool shimmy_manifest_install_pack(const char *root,
                                  ShimmyManifest *m,
                                  const char *stage_dir,
                                  const char *key,
                                  const char *media_sha256,
                                  uint32_t schema,
                                  char *err,
                                  size_t err_cap);

/* Removes pack key, every file it owns and its folder, then saves the manifest. A key that is not
 * installed answers true. */
bool shimmy_manifest_remove_pack(const char *root, ShimmyManifest *m, const char *key, char *err, size_t err_cap);

/* Removes every pack. */
bool shimmy_manifest_remove_all_packs(const char *root, ShimmyManifest *m, char *err, size_t err_cap);

/* Writes the lowercase hex SHA-256 of a file or of bytes into out (SHIMMY_SHA256_HEX_LEN + 1). */
bool shimmy_manifest_sha256_file(const char *path, char *out, size_t out_cap);
void shimmy_manifest_sha256_bytes(const void *data, size_t len, char *out, size_t out_cap);

/* Boot check shared by the Installer, the Portable Archive and Android: answers true when the
 * manifest at root lists a pack at schema. A missing manifest answers false and leaves *found
 * false. found may be NULL. */
bool shimmy_manifest_ready(const char *root, uint32_t schema, bool *found);

#ifdef __cplusplus
}
#endif

#endif
