/* SPDX-License-Identifier: MIT */
/* The tree walk of the release standard, its release file rules and its Markdown bounds. */

#include "shimmy_standard_internal.h"
#include "shimmy_format.h"
#include "shimmy_fs.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

/** Bounds of a Markdown file and of the README, and the first guess of a file size. */
enum {
    MARKDOWN_MAX_LINES = 150,
    MARKDOWN_MAX_BYTES = 8192,
    README_MAX_LINES = 80,
    README_MAX_BYTES = 4096,
    READ_FIRST_BYTES = 4096,
    LIST_FIRST_ITEMS = 64
};

static const char WORKFLOW_DIR[] = ".github/workflows";
static const char RULE_INSTALLER[] = "release.installer";
static const char RULE_PORTABLE[] = "release.portable";
static const char RULE_MARKDOWN[] = "release.markdown";

void shimmy_standard_report(StandardRun *run, const char *path, const char *rule, const char *message)
{
    ++run->findings;
    run->report(path, rule, message, run->userdata);
}

size_t shimmy_standard_line(const char *text, size_t offset)
{
    size_t line = 1;
    for (size_t i = 0; i < offset; ++i) {
        line += text[i] == '\n';
    }
    return line;
}

void shimmy_standard_report_at(StandardRun *run, const char *rel, const char *rule, const char *message, size_t line)
{
    char where[STANDARD_PATH_BYTES];
    shimmy_format_clip(where, sizeof where, "%s:%zu", rel, line);
    shimmy_standard_report(run, where, rule, message);
}

/** Makes room for need bytes. A failure marks the run as failed. */
static bool reserve(StandardRun *run, StandardText *text, size_t need)
{
    if (need <= text->cap) {
        return true;
    }
    size_t cap = text->cap ? text->cap : READ_FIRST_BYTES;
    while (cap < need) {
        cap *= 2;
    }
    char *data = realloc(text->data, cap);
    if (!data) {
        run->failed = true;
        return false;
    }
    text->data = data;
    text->cap = cap;
    return true;
}

bool shimmy_standard_append(StandardRun *run, StandardText *text, const char *data, size_t len)
{
    if (!reserve(run, text, text->len + len + 1)) {
        return false;
    }
    memcpy(text->data + text->len, data, len);
    text->len += len;
    text->data[text->len] = '\0';
    return true;
}

/** Builds the full path of a path below root. A failure marks the run as failed. */
static bool full_path(StandardRun *run, const char *rel, char *out, size_t cap)
{
    if (shimmy_fs_join(out, cap, run->root, rel)) {
        return true;
    }
    run->failed = true;
    return false;
}

bool shimmy_standard_read(StandardRun *run, const char *rel, StandardText *text)
{
    char path[STANDARD_PATH_BYTES];
    text->len = 0;
    if (!full_path(run, rel, path, sizeof path) || !reserve(run, text, READ_FIRST_BYTES)) {
        return false;
    }
    /* A read that fills the buffer may have left bytes behind, so it runs again with a larger one. */
    for (;;) {
        size_t room = text->cap - 1;
        int64_t got = shimmy_fs_read_head(path, text->data, room);
        if (got < 0) {
            run->failed = true;
            return false;
        }
        if ((size_t)got < room) {
            text->len = (size_t)got;
            text->data[text->len] = '\0';
            return true;
        }
        if (!reserve(run, text, text->cap * 2)) {
            return false;
        }
    }
}

bool shimmy_standard_push(StandardRun *run, StandardList *list, const char *item)
{
    if (list->count == list->cap) {
        size_t cap = list->cap ? list->cap * 2 : LIST_FIRST_ITEMS;
        char **items = (char **)realloc((void *)list->items, cap * sizeof *items);
        if (!items) {
            run->failed = true;
            return false;
        }
        list->items = items;
        list->cap = cap;
    }
    size_t len = strlen(item) + 1;
    char *copy = malloc(len);
    if (!copy) {
        run->failed = true;
        return false;
    }
    memcpy(copy, item, len);
    list->items[list->count++] = copy;
    return true;
}

/** Orders two list items by their bytes. */
static int by_bytes(const void *left, const void *right)
{
    return strcmp(*(char *const *)left, *(char *const *)right);
}

void shimmy_standard_sort(StandardList *list)
{
    if (list->count > 1) {
        qsort((void *)list->items, list->count, sizeof *list->items, by_bytes);
    }
}

void shimmy_standard_list_free(StandardList *list)
{
    for (size_t i = 0; i < list->count; ++i) {
        free(list->items[i]);
    }
    free((void *)list->items);
    *list = (StandardList){0};
}

/** Tells whether a path ends in the suffix. */
static bool ends_with(const char *path, const char *suffix)
{
    size_t len = strlen(path);
    size_t tail = strlen(suffix);
    return len >= tail && strcmp(path + len - tail, suffix) == 0;
}

/** Tells whether a path ends in one of the suffixes. */
static bool ends_with_any(const char *path, const char *const *suffixes, size_t count)
{
    for (size_t i = 0; i < count; ++i) {
        if (ends_with(path, suffixes[i])) {
            return true;
        }
    }
    return false;
}

bool shimmy_standard_is_source(const char *rel)
{
    static const char *const suffixes[] = {".c", ".h", ".cc", ".cpp", ".cxx", ".hh", ".hpp", ".hxx", ".inl"};
    return ends_with_any(rel, suffixes, sizeof suffixes / sizeof suffixes[0]);
}

/** Tells whether a folder is one the check never reads. */
static bool skipped_folder(const char *name)
{
    if (name[0] == '.' || strncmp(name, "build", strlen("build")) == 0) {
        return true;
    }
    return strcmp(name, "node_modules") == 0 || strcmp(name, "__pycache__") == 0;
}

/** The folder a walk is listing and the paths it still has to read. */
typedef struct {
    StandardRun *run;
    StandardList folders;
    const char *at;
} Walk;

/** Sorts one listed entry into the files or the folders still to list. */
static bool take_entry(const char *name, bool is_dir, void *userdata)
{
    Walk *walk = userdata;
    char rel[STANDARD_PATH_BYTES];
    const char *slash = walk->at[0] ? "/" : "";
    if (!shimmy_format(rel, sizeof rel, "%s%s%s", walk->at, slash, name)) {
        walk->run->failed = true;
        return false;
    }
    if (is_dir) {
        return skipped_folder(name) || shimmy_standard_push(walk->run, &walk->folders, rel);
    }
    if (strncmp(name, ".git", strlen(".git")) == 0) {
        return true;
    }
    char path[STANDARD_PATH_BYTES];
    if (!full_path(walk->run, rel, path, sizeof path)) {
        return false;
    }
    /* A link to a folder lists as a file and is not followed. */
    return shimmy_fs_is_dir(path) || shimmy_standard_push(walk->run, &walk->run->files, rel);
}

/** Lists every file of the tree into the run. */
static void walk_tree(StandardRun *run)
{
    Walk walk = {.run = run};
    shimmy_standard_push(run, &walk.folders, "");
    for (size_t i = 0; i < walk.folders.count && !run->failed; ++i) {
        char path[STANDARD_PATH_BYTES];
        walk.at = walk.folders.items[i];
        bool whole = walk.at[0] ? full_path(run, walk.at, path, sizeof path)
                                : shimmy_fs_copy_path(path, sizeof path, run->root);
        if (!whole || !shimmy_fs_list(path, take_entry, &walk)) {
            run->failed = true;
        }
    }
    shimmy_standard_list_free(&walk.folders);
    shimmy_standard_sort(&run->files);
}

/** Tells whether a file is a workflow of the release. */
static bool is_workflow(const char *rel)
{
    size_t len = strlen(WORKFLOW_DIR);
    if (strncmp(rel, WORKFLOW_DIR, len) != 0 || rel[len] != '/') {
        return false;
    }
    return !strchr(rel + len + 1, '/') && ends_with(rel, ".yml");
}

/** Reads every workflow in lower case. The walk skips hidden folders, so this lists the folder itself. */
static bool take_workflow(const char *name, bool is_dir, void *userdata)
{
    Walk *walk = userdata;
    char rel[STANDARD_PATH_BYTES];
    if (is_dir) {
        return true;
    }
    if (!shimmy_format(rel, sizeof rel, "%s/%s", WORKFLOW_DIR, name)) {
        walk->run->failed = true;
        return false;
    }
    return !is_workflow(rel) || shimmy_standard_push(walk->run, &walk->folders, rel);
}

/** Joins the text of every workflow, in lower case. */
static void read_workflows(StandardRun *run, StandardText *flows)
{
    Walk walk = {.run = run};
    char path[STANDARD_PATH_BYTES];
    if (!full_path(run, WORKFLOW_DIR, path, sizeof path) || !shimmy_fs_list(path, take_workflow, &walk)) {
        run->failed = true;
    }
    shimmy_standard_sort(&walk.folders);
    StandardText one = {0};
    for (size_t i = 0; i < walk.folders.count && !run->failed; ++i) {
        if (shimmy_standard_read(run, walk.folders.items[i], &one)) {
            shimmy_standard_append(run, flows, one.data, one.len);
            shimmy_standard_append(run, flows, "\n", 1);
        }
    }
    for (size_t i = 0; i < flows->len; ++i) {
        flows->data[i] = (char)tolower((unsigned char)flows->data[i]);
    }
    free(one.data);
    shimmy_standard_list_free(&walk.folders);
}

/** One file or step the release workflows must hold. */
typedef struct {
    const char *needle;
    const char *rule;
    const char *message;
} Need;

/** Checks that the workflows publish, hash, scan and attest every release file. */
static void workflow_rules(StandardRun *run, const char *flows)
{
    static const Need needs[] = {
        {"installer.exe", RULE_INSTALLER, "publish the Installer file, an exe ending in installer.exe"},
        {"installer.run", RULE_INSTALLER, "publish the Installer file, a run ending in installer.run"},
        {"installer.apk", RULE_INSTALLER, "publish the Installer file, an apk ending in installer.apk"},
        {"portable.zip", RULE_PORTABLE, "publish the Portable archive, a Windows zip ending in portable.zip"},
        {"portable.tar.gz", RULE_PORTABLE, "publish the Portable archive, a Linux tar.gz ending in portable.tar.gz"},
        {"sha256sums", "release.checksums", "publish SHA256SUMS for every release file"},
    };
    if (!flows[0]) {
        shimmy_standard_report(run, WORKFLOW_DIR, RULE_INSTALLER, "no release workflow found");
    }
    for (size_t i = 0; i < sizeof needs / sizeof needs[0]; ++i) {
        if (!strstr(flows, needs[i].needle)) {
            shimmy_standard_report(run, WORKFLOW_DIR, needs[i].rule, needs[i].message);
        }
    }
    if (!shimmy_standard_has_scan(flows)) {
        shimmy_standard_report(run, WORKFLOW_DIR, "release.scan", "scan the files with YARA-X");
    }
    if (!strstr(flows, "attest-build-provenance")) {
        shimmy_standard_report(run, WORKFLOW_DIR, "release.attest", "attest the build provenance of every file");
    }
}

/** Tells whether a file is a packaging script. */
static bool is_packaging(const char *rel)
{
    static const char *const folders[] = {"packaging/", "cmake/", "tools/"};
    static const char *const suffixes[] = {".cmake", ".txt", ".sh", ".yml"};
    for (size_t i = 0; i < sizeof folders / sizeof folders[0]; ++i) {
        if (strncmp(rel, folders[i], strlen(folders[i])) == 0) {
            return ends_with_any(rel, suffixes, sizeof suffixes / sizeof suffixes[0]);
        }
    }
    return false;
}

/** Joins the packaging scripts and checks that they write the Portable marker. */
static void marker_rule(StandardRun *run)
{
    StandardText one = {0};
    StandardText packaging = {0};
    shimmy_standard_append(run, &packaging, "", 0);
    for (size_t i = 0; i < run->files.count && !run->failed; ++i) {
        if (is_packaging(run->files.items[i]) && shimmy_standard_read(run, run->files.items[i], &one)) {
            shimmy_standard_append(run, &packaging, one.data, one.len);
            shimmy_standard_append(run, &packaging, "\n", 1);
        }
    }
    free(one.data);
    bool marked = false;
    if (!run->failed && packaging.data) {
        marked = strstr(packaging.data, "portable.txt") || strstr(packaging.data, "ShimmyPortableArchive");
    }
    free(packaging.data);
    if (!run->failed && !marked) {
        shimmy_standard_report(run, "packaging", "release.marker",
                               "the Portable archive needs portable.txt beside the game");
    }
}

/** Counts lines the way an editor does, a last line without a newline included. */
static size_t line_count(const StandardText *text)
{
    size_t lines = 0;
    for (size_t i = 0; i < text->len; ++i) {
        lines += text->data[i] == '\n';
    }
    return lines + (text->len > 0 && text->data[text->len - 1] != '\n');
}

/** Tells whether a line of the text starts a pipe table. */
static bool has_table(const char *text)
{
    bool start = true;
    for (; *text; ++text) {
        if (start && *text == '|') {
            return true;
        }
        bool indent = start && isspace((unsigned char)*text) != 0;
        start = *text == '\n' || indent;
    }
    return false;
}

/** Checks the bounds of one Markdown file. */
static void markdown_file(StandardRun *run, const char *rel, const StandardText *text)
{
    bool readme = strcmp(rel, "README.md") == 0;
    size_t max_lines = readme ? README_MAX_LINES : MARKDOWN_MAX_LINES;
    size_t lines = line_count(text);
    char message[STANDARD_MESSAGE_BYTES];
    if (lines > max_lines) {
        shimmy_format_clip(message, sizeof message, "%zu lines, the bound is %zu", lines, max_lines);
        shimmy_standard_report(run, rel, RULE_MARKDOWN, message);
    }
    size_t max_bytes = readme ? README_MAX_BYTES : MARKDOWN_MAX_BYTES;
    if (text->len > max_bytes) {
        shimmy_format_clip(message, sizeof message, "%zu bytes, the bound is %zu", text->len, max_bytes);
        shimmy_standard_report(run, rel, RULE_MARKDOWN, message);
    }
    if (readme && has_table(text->data)) {
        shimmy_standard_report(run, rel, RULE_MARKDOWN, "the README holds a pipe table");
    }
    if (strstr(text->data, "\xc2\xb7")) {
        shimmy_standard_report(run, rel, RULE_MARKDOWN, "a middle dot is never written");
    }
}

/** Checks every Markdown file of the tree. */
static void markdown_rules(StandardRun *run)
{
    StandardText text = {0};
    for (size_t i = 0; i < run->files.count && !run->failed; ++i) {
        const char *rel = run->files.items[i];
        if (ends_with(rel, ".md") && shimmy_standard_read(run, rel, &text)) {
            markdown_file(run, rel, &text);
        }
    }
    free(text.data);
}

bool shimmy_standard_check(const char *root, ShimmyStandardFn report, void *userdata, size_t *findings)
{
    StandardRun run = {.root = root, .report = report, .userdata = userdata};
    *findings = 0;
    if (!shimmy_fs_is_dir(root)) {
        return false;
    }
    walk_tree(&run);
    StandardText flows = {0};
    shimmy_standard_append(&run, &flows, "", 0);
    read_workflows(&run, &flows);
    if (!run.failed && flows.data) {
        workflow_rules(&run, flows.data);
        marker_rule(&run);
        markdown_rules(&run);
    }
    if (!run.failed) {
        shimmy_standard_ui(&run);
    }
    free(flows.data);
    shimmy_standard_list_free(&run.files);
    *findings = run.findings;
    return !run.failed;
}
