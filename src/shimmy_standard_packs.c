/* SPDX-License-Identifier: MIT */
/* The rules of packs, the install manifest, host hotkeys and the strings a player reads. */

#include "shimmy_standard_internal.h"
#include "shimmy_format.h"
#include "shimmy_fs.h"

#include <stdlib.h>
#include <string.h>

static const char RULE_MANIFEST[] = "release.install-manifest";
static const char RULE_EDITION[] = "release.pack-edition";
static const char RULE_BUCKET[] = "release.user-bucket";
static const char SCHEMA_KEY[] = "pack_schema_version";
static const char PACKAGING[] = "packaging";

/** What the manifests and the sources say about packs. */
typedef struct {
    StandardText manifest; /* The text of every install manifest. */
    bool has_manifest;
    bool sources_name_schema;
    bool has_folder; /* The tree has a packs folder. */
} Packs;

/** Reads the install manifests of the root and of packaging. */
static void read_manifests(StandardRun *run, Packs *packs)
{
    static const char *const names[] = {
        "install-manifest.json",           "install-manifest.toml",           "install-manifest.yml",
        "packaging/install-manifest.json", "packaging/install-manifest.toml", "packaging/install-manifest.yml",
    };
    StandardText one = {0};
    shimmy_standard_append(run, &packs->manifest, "", 0);
    for (size_t i = 0; i < sizeof names / sizeof names[0] && !run->failed; ++i) {
        char path[STANDARD_PATH_BYTES];
        if (!shimmy_fs_join(path, sizeof path, run->root, names[i]) || !shimmy_fs_exists(path)) {
            continue;
        }
        if (shimmy_standard_read(run, names[i], &one)) {
            shimmy_standard_append(run, &packs->manifest, one.data, one.len);
            shimmy_standard_append(run, &packs->manifest, "\n", 1);
            packs->has_manifest = true;
        }
    }
    free(one.data);
}

/** Tells whether any source names the pack schema version. */
static bool sources_name_schema(StandardRun *run)
{
    StandardText text = {0};
    bool named = false;
    for (size_t i = 0; i < run->files.count && !named && !run->failed; ++i) {
        const char *rel = run->files.items[i];
        if (shimmy_standard_is_source(rel) && shimmy_standard_read(run, rel, &text)) {
            named = strstr(text.data, SCHEMA_KEY) != NULL;
        }
    }
    free(text.data);
    return named;
}

/** Checks what the install manifest must hold and that a source reads it. */
static void manifest_rules(StandardRun *run, const Packs *packs)
{
    const char *manifest = packs->manifest.data;
    if (!packs->has_manifest) {
        shimmy_standard_report(run, PACKAGING, RULE_MANIFEST, "no install-manifest file");
    } else if (!shimmy_standard_has_key(manifest, SCHEMA_KEY, STANDARD_VALUE_NUMBER, false)) {
        shimmy_standard_report(run, "install-manifest", RULE_MANIFEST, "pack_schema_version is not set");
    }
    if (!packs->sources_name_schema) {
        shimmy_standard_report(run, "src", RULE_MANIFEST, "no source reads pack_schema_version");
    }
    if (packs->has_manifest && !shimmy_standard_has_key(manifest, "user_bucket", STANDARD_VALUE_ANY, false)) {
        shimmy_standard_report(run, "install-manifest", RULE_BUCKET, "the manifest does not name the user_bucket");
    }
}

/** Reports every line of one text that removes the user folder. */
static void bucket_lines(StandardRun *run, const char *rel, const char *text)
{
    size_t number = 1;
    while (*text) {
        size_t len = strcspn(text, "\n");
        if (shimmy_standard_destroys_user(text, len)) {
            shimmy_standard_report_at(run, rel, RULE_BUCKET, "the user bucket is never removed", number);
        }
        text += len;
        if (*text == '\n') {
            ++text;
            ++number;
        }
    }
}

/** Tells whether a text speaks about packs at all. */
static bool about_packs(const char *text)
{
    static const char *const words[] = {"pack", "packs", "edition"};
    for (size_t i = 0; i < sizeof words / sizeof words[0]; ++i) {
        size_t len = strlen(words[i]);
        for (const char *p = shimmy_standard_find_ci(text, words[i]); p;
             p = shimmy_standard_find_ci(p + 1, words[i])) {
            if (shimmy_standard_alone(text, p, len)) {
                return true;
            }
        }
    }
    return shimmy_standard_find_ci(text, SCHEMA_KEY) != NULL;
}

/** Reports every legacy path word of one text that speaks about packs. */
static void legacy_words(StandardRun *run, const char *rel, const char *text)
{
    if (!about_packs(text)) {
        return;
    }
    for (const char *p = text; *p; ++p) {
        size_t len = shimmy_standard_legacy_word(text, p);
        if (!len) {
            continue;
        }
        char message[STANDARD_MESSAGE_BYTES];
        shimmy_format_clip(message, sizeof message, "%.*s is a legacy path, a pack has one format and no fallback",
                           (int)len, p);
        shimmy_standard_report_at(run, rel, "release.legacy-fallback", message,
                                  shimmy_standard_line(text, (size_t)(p - text)));
        p += len - 1;
    }
}

/** A rule that reads one source or the joined packaging text. */
typedef void (*TextRule)(StandardRun *run, const char *rel, const char *text);

/** Runs a rule over every source and then over the packaging text. */
static void each_text(StandardRun *run, TextRule rule)
{
    StandardText text = {0};
    for (size_t i = 0; i < run->files.count && !run->failed; ++i) {
        const char *rel = run->files.items[i];
        if (shimmy_standard_is_source(rel) && shimmy_standard_read(run, rel, &text)) {
            rule(run, rel, text.data);
        }
    }
    free(text.data);
    if (!run->failed) {
        rule(run, PACKAGING, run->packaging.data);
    }
}

/** The folders of packs and the run that reads them. */
typedef struct {
    StandardRun *run;
    StandardList names;
} PackList;

/** Keeps the name of each pack folder. */
static bool take_pack(const char *name, bool is_dir, void *userdata)
{
    PackList *list = userdata;
    return !is_dir || shimmy_standard_push(list->run, &list->names, name);
}

/** Checks that one pack has a manifest that names its edition. */
static void pack_folder(StandardRun *run, const char *name)
{
    static const char *const manifests[] = {"pack.toml", "pack.json", "manifest.toml", "manifest.json"};
    char rel[STANDARD_PATH_BYTES];
    char path[STANDARD_PATH_BYTES];
    bool found = false;
    bool named = false;
    StandardText text = {0};
    for (size_t i = 0; i < sizeof manifests / sizeof manifests[0] && !run->failed; ++i) {
        if (!shimmy_format(rel, sizeof rel, "packs/%s/%s", name, manifests[i]) ||
            !shimmy_fs_join(path, sizeof path, run->root, rel)) {
            run->failed = true;
        } else if (shimmy_fs_exists(path) && shimmy_standard_read(run, rel, &text)) {
            found = true;
            named = named || shimmy_standard_has_key(text.data, "edition", STANDARD_VALUE_WORD, true);
        }
    }
    free(text.data);
    shimmy_format_clip(rel, sizeof rel, "packs/%s", name);
    if (!found) {
        shimmy_standard_report(run, rel, RULE_EDITION, "the pack has no manifest");
    } else if (!named) {
        shimmy_standard_report(run, rel, RULE_EDITION, "the manifest has no edition key");
    }
}

/** Checks every pack under the packs folder. */
static void edition_rules(StandardRun *run, const char *packs_path)
{
    PackList list = {.run = run};
    if (!shimmy_fs_list(packs_path, take_pack, &list)) {
        run->failed = true;
    }
    shimmy_standard_sort(&list.names);
    for (size_t i = 0; i < list.names.count && !run->failed; ++i) {
        pack_folder(run, list.names.items[i]);
    }
    shimmy_standard_list_free(&list.names);
}

void shimmy_standard_packs(StandardRun *run)
{
    Packs packs = {0};
    char folder[STANDARD_PATH_BYTES];
    if (!shimmy_fs_join(folder, sizeof folder, run->root, "packs")) {
        run->failed = true;
        return;
    }
    read_manifests(run, &packs);
    packs.sources_name_schema = sources_name_schema(run);
    packs.has_folder = shimmy_fs_is_dir(folder);
    bool scripted = !run->failed && strstr(run->packaging.data, SCHEMA_KEY);
    bool applies = packs.has_folder || packs.has_manifest;
    bool wanted = applies || packs.sources_name_schema || scripted;
    if (!run->failed && wanted) {
        manifest_rules(run, &packs);
        each_text(run, bucket_lines);
        if (packs.has_folder) {
            edition_rules(run, folder);
        }
        each_text(run, legacy_words);
    }
    free(packs.manifest.data);
}

/** Reports every banned host hotkey of one source. */
static void hotkeys(StandardRun *run, const char *rel, const char *text)
{
    for (const char *p = text; *p; ++p) {
        size_t len = shimmy_standard_hotkey(text, p);
        if (!len) {
            continue;
        }
        char message[STANDARD_MESSAGE_BYTES];
        shimmy_format_clip(message, sizeof message, "%.*s is a banned host hotkey", (int)len, p);
        shimmy_standard_report_at(run, rel, "release.hotkey", message,
                                  shimmy_standard_line(text, (size_t)(p - text)));
        p += len - 1;
    }
}

/** Tells whether the line of p is a preprocessor line. */
static bool on_directive(const char *text, const char *p)
{
    while (p > text && p[-1] != '\n') {
        --p;
    }
    return p[strspn(p, " \t\r")] == '#';
}

/** Returns the first toolkit name inside the first len bytes of body, or null, and its length. */
static const char *toolkit_name(const char *body, size_t len, size_t *name_len)
{
    static const char *const names[] = {"shimmy", "cakeunbake"};
    const char *first = NULL;
    for (size_t i = 0; i < sizeof names / sizeof names[0]; ++i) {
        const char *hit = shimmy_standard_find_ci(body, names[i]);
        bool inside = hit && hit + strlen(names[i]) <= body + len;
        bool earlier = !first || hit < first;
        if (inside && earlier) {
            first = hit;
            *name_len = strlen(names[i]);
        }
    }
    return first;
}

/** Reports one literal that shows a toolkit name to the player. */
static void leaked_name(StandardRun *run, const char *rel, const char *text, const char *literal, size_t len)
{
    const char *body = literal + 1;
    size_t body_len = len - 2;
    size_t name_len = 0;
    const char *name = toolkit_name(body, body_len, &name_len);
    if (!name || on_directive(text, literal) || shimmy_standard_path_like(body, body_len)) {
        return;
    }
    char message[STANDARD_MESSAGE_BYTES];
    shimmy_format_clip(message, sizeof message, "the internal name %.*s is in a user facing string", (int)name_len,
                       name);
    shimmy_standard_report_at(run, rel, "release.ui-leak", message,
                              shimmy_standard_line(text, (size_t)(literal - text)));
}

/** Reports every string of one source that names a toolkit. */
static void leaks(StandardRun *run, const char *rel, const char *text)
{
    for (const char *p = text; *p; ++p) {
        size_t len = shimmy_standard_literal(p);
        if (len) {
            leaked_name(run, rel, text, p, len);
            p += len - 1;
        }
    }
}

void shimmy_standard_ui(StandardRun *run)
{
    StandardText text = {0};
    for (size_t i = 0; i < run->files.count && !run->failed; ++i) {
        const char *rel = run->files.items[i];
        if (shimmy_standard_is_source(rel) && shimmy_standard_read(run, rel, &text)) {
            hotkeys(run, rel, text.data);
            leaks(run, rel, text.data);
        }
    }
    free(text.data);
}
