/* SPDX-License-Identifier: MIT */
/*
 * shimmy_gate: the shared, generic repository hygiene gate.
 *
 * One C file with no dependency beyond the C library and git. It builds in well under a second:
 *   cc -O1 -o shimmy_gate tools/shimmy_gate.c
 *
 * Usage: shimmy_gate <check>... [options]
 *   Checks:
 *     language   no second language beside C, C++, CMake and shell
 *     markdown   size bounds for tracked markdown, no pipe table in the README
 *     format     no conflict markers, trailing blanks, CR line ends or missing final newline
 *     leak       no private tooling paths, hosts or commands tracked
 *     commit     one lowercase line, at most 80 characters, no body, no wip
 *     all        language, markdown, format and leak
 *   Options:
 *     --root DIR           repository root (default: the current directory)
 *     --files FILE         newline separated tracked file list (default: git ls-files)
 *     --allow PREFIX       language check skips paths under PREFIX (repeatable)
 *     --skip PREFIX        every file check skips paths under PREFIX, such as vendored code (repeatable)
 *     --md-exempt PREFIX  markdown check skips files whose name starts with PREFIX (repeatable)
 *     --leak-word TEXT     extra text the leak check refuses (repeatable)
 *     --message-file FILE  commit check reads this message (repeatable)
 *     --rev REV            commit check reads the message of this commit (repeatable)
 *   Exit status: 0 pass, 1 a check failed, 2 bad usage or unreadable input.
 */
#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <direct.h>
#define gate_popen _popen
#define gate_pclose _pclose
#define gate_chdir _chdir
#else
#include <unistd.h>
#define gate_popen popen
#define gate_pclose pclose
#define gate_chdir chdir
#endif

typedef struct {
    FILE *out;
    int failures;
} gate_report;

typedef struct {
    char *data;
    size_t len;
} gate_buf;

typedef struct {
    const char **items;
    size_t count;
} gate_list;

static void gate_fail(gate_report *r, const char *check, const char *path, const char *fmt, ...)
{
    va_list ap;
    r->failures++;
    fprintf(r->out, "gate: %s: %s: ", check, path);
    va_start(ap, fmt);
    vfprintf(r->out, fmt, ap);
    va_end(ap);
    fputc('\n', r->out);
}

static int gate_lower(int c)
{
    return (c >= 'A' && c <= 'Z') ? c + ('a' - 'A') : c;
}

static int gate_is_alnum(int c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

static int gate_starts_with(const char *s, const char *prefix)
{
    return strncmp(s, prefix, strlen(prefix)) == 0;
}

/* Case folded suffix test on a whole path. */
static int gate_has_ext(const char *path, const char *ext)
{
    size_t n = strlen(path), e = strlen(ext), i;
    if (n < e) {
        return 0;
    }
    for (i = 0; i < e; i++) {
        if (gate_lower((unsigned char)path[n - e + i]) != gate_lower((unsigned char)ext[i])) {
            return 0;
        }
    }
    return 1;
}

static const char *gate_basename(const char *path)
{
    const char *slash = strrchr(path, '/');
    const char *back = strrchr(path, '\\');
    if (back && (!slash || back > slash)) {
        slash = back;
    }
    return slash ? slash + 1 : path;
}

/* Finds needle in data[0..len); a plain scan, since the inputs are small. */
static const char *gate_find(const char *data, size_t len, const char *needle)
{
    size_t n = strlen(needle), i;
    if (n == 0 || len < n) {
        return NULL;
    }
    for (i = 0; i + n <= len; i++) {
        if (data[i] == needle[0] && memcmp(data + i, needle, n) == 0) {
            return data + i;
        }
    }
    return NULL;
}

/* ---- language ---------------------------------------------------------------------------------- */

static const char *const k_foreign_ext[] = {
    ".py", ".pyw", ".java", ".kt", ".kts", ".gradle", ".groovy", ".scala", ".js", ".mjs", ".cjs", ".jsx",
    ".ts", ".tsx", ".rb", ".pl", ".pm", ".lua", ".go", ".rs", ".php", ".cs", ".swift", ".dart", ".ex", ".exs",
    ".clj", ".hs", ".r", ".jl", ".vb", ".fs",
};

static const char *const k_foreign_names[] = {".ruff.toml", "ruff.toml", "pyproject.toml", "package.json",
                                              "Cargo.toml", "go.mod", "Gemfile", "build.gradle"};

static const char *const k_foreign_interp[] = {"python", "node", "nodejs", "ruby", "perl", "lua",
                                               "php",    "deno", "bun",    "tsx",  "ts-node"};

static void gate_check_language_path(gate_report *r, const char *path)
{
    size_t i;
    const char *base = gate_basename(path);
    for (i = 0; i < sizeof k_foreign_ext / sizeof *k_foreign_ext; i++) {
        if (gate_has_ext(path, k_foreign_ext[i])) {
            gate_fail(r, "language", path, "foreign language file (%s)", k_foreign_ext[i]);
            return;
        }
    }
    for (i = 0; i < sizeof k_foreign_names / sizeof *k_foreign_names; i++) {
        if (strcmp(base, k_foreign_names[i]) == 0) {
            gate_fail(r, "language", path, "foreign language project file (%s)", base);
            return;
        }
    }
}

/* A first line shebang naming a foreign interpreter, as a whole path or env argument word. */
static void gate_check_language_text(gate_report *r, const char *path, const char *data, size_t len)
{
    size_t end = 0, i, start;
    if (len < 2 || data[0] != '#' || data[1] != '!') {
        return;
    }
    while (end < len && data[end] != '\n') {
        end++;
    }
    start = 2;
    while (start < end) {
        size_t word_end = start, k;
        while (word_end < end && data[word_end] != '/' && data[word_end] != ' ' && data[word_end] != '\t' &&
               data[word_end] != '\r') {
            word_end++;
        }
        for (k = 0; k < sizeof k_foreign_interp / sizeof *k_foreign_interp; k++) {
            size_t n = strlen(k_foreign_interp[k]);
            if (word_end - start >= n && memcmp(data + start, k_foreign_interp[k], n) == 0) {
                int rest_ok = 1;
                for (i = start + n; i < word_end; i++) {
                    if (!(data[i] >= '0' && data[i] <= '9') && data[i] != '.') {
                        rest_ok = 0;
                    }
                }
                if (rest_ok) {
                    gate_fail(r, "language", path, "foreign language shebang (%s)", k_foreign_interp[k]);
                    return;
                }
            }
        }
        start = word_end + 1;
    }
}

/* ---- commit ------------------------------------------------------------------------------------ */

static void gate_check_message(gate_report *r, const char *label, const char *msg, size_t len)
{
    size_t end = len, i, sub_len;
    while (end > 0 && (msg[end - 1] == '\n' || msg[end - 1] == '\r' || msg[end - 1] == ' ' ||
                       msg[end - 1] == '\t')) {
        end--;
    }
    if (end == 0) {
        gate_fail(r, "commit", label, "empty message");
        return;
    }
    for (i = 0; i < end; i++) {
        if (msg[i] == '\n') {
            gate_fail(r, "commit", label, "message has more than one line, use one line and no body");
            return;
        }
    }
    sub_len = end;
    if (sub_len > 80) {
        gate_fail(r, "commit", label, "subject is %lu characters, at most 80", (unsigned long)sub_len);
    }
    if (msg[0] == ' ' || msg[0] == '\t') {
        gate_fail(r, "commit", label, "subject starts with a blank");
    }
    for (i = 0; i < sub_len; i++) {
        if (msg[i] >= 'A' && msg[i] <= 'Z') {
            gate_fail(r, "commit", label, "subject has an uppercase letter, write it all lowercase");
            break;
        }
    }
    if (gate_starts_with(msg, "wip") && (sub_len == 3 || !gate_is_alnum((unsigned char)msg[3]))) {
        gate_fail(r, "commit", label, "wip commits are not accepted");
    }
    if (gate_starts_with(msg, "fixup!") || gate_starts_with(msg, "squash!")) {
        gate_fail(r, "commit", label, "fixup and squash commits are not accepted");
    }
}

/* ---- markdown ---------------------------------------------------------------------------------- */

static size_t gate_count_lines(const char *data, size_t len)
{
    size_t i, n = 0;
    for (i = 0; i < len; i++) {
        if (data[i] == '\n') {
            n++;
        }
    }
    if (len > 0 && data[len - 1] != '\n') {
        n++;
    }
    return n;
}

static int gate_is_pipe_table_line(const char *line, size_t n)
{
    size_t i = 0;
    int pipes = 0;
    while (i < n && (line[i] == ' ' || line[i] == '\t')) {
        i++;
    }
    if (i >= n || line[i] != '|') {
        return 0;
    }
    for (; i < n; i++) {
        if (line[i] == '|') {
            pipes++;
        }
    }
    return pipes >= 2;
}

static void gate_check_markdown(gate_report *r, const char *path, const char *data, size_t len)
{
    size_t lines, max_lines, max_bytes, i, start = 0;
    int readme = strcmp(path, "README.md") == 0;
    if (!gate_has_ext(path, ".md")) {
        return;
    }
    max_lines = readme ? 80 : 150;
    max_bytes = readme ? 4096 : 8192;
    lines = gate_count_lines(data, len);
    if (lines > max_lines) {
        gate_fail(r, "markdown", path, "%lu lines, at most %lu", (unsigned long)lines, (unsigned long)max_lines);
    }
    if (len > max_bytes) {
        gate_fail(r, "markdown", path, "%lu bytes, at most %lu", (unsigned long)len, (unsigned long)max_bytes);
    }
    if (!readme) {
        return;
    }
    for (i = 0; i <= len; i++) {
        if (i == len || data[i] == '\n') {
            if (gate_is_pipe_table_line(data + start, i - start)) {
                gate_fail(r, "markdown", path, "pipe table at line %lu, use bullets",
                          (unsigned long)gate_count_lines(data, i));
                return;
            }
            start = i + 1;
        }
    }
}

/* ---- format ------------------------------------------------------------------------------------ */

static const char *const k_format_ext[] = {".c", ".h", ".cc", ".cpp", ".cxx", ".hpp", ".hh", ".cmake", ".sh", ".md", ".yml", ".yaml"};

static int gate_format_applies(const char *path)
{
    size_t i;
    if (strcmp(gate_basename(path), "CMakeLists.txt") == 0) {
        return 1;
    }
    for (i = 0; i < sizeof k_format_ext / sizeof *k_format_ext; i++) {
        if (gate_has_ext(path, k_format_ext[i])) {
            return 1;
        }
    }
    return 0;
}

static void gate_check_format(gate_report *r, const char *path, const char *data, size_t len)
{
    size_t i, start = 0, line_no = 1;
    int markdown = gate_has_ext(path, ".md");
    int reported_cr = 0, reported_blank = 0;
    if (!gate_format_applies(path) || len == 0) {
        return;
    }
    if (data[len - 1] != '\n') {
        gate_fail(r, "format", path, "no newline at end of file");
    }
    for (i = 0; i <= len; i++) {
        if (i == len || data[i] == '\n') {
            size_t n = i - start;
            const char *line = data + start;
            if (n > 0 && line[n - 1] == '\r') {
                if (!reported_cr) {
                    gate_fail(r, "format", path, "carriage return at line %lu, use LF line ends", (unsigned long)line_no);
                    reported_cr = 1;
                }
                n--;
            }
            if (!markdown && !reported_blank && n > 0 && (line[n - 1] == ' ' || line[n - 1] == '\t')) {
                gate_fail(r, "format", path, "trailing blank at line %lu", (unsigned long)line_no);
                reported_blank = 1;
            }
            if (n >= 7 && (memcmp(line, "<<<<<<<", 7) == 0 || memcmp(line, ">>>>>>>", 7) == 0)) {
                gate_fail(r, "format", path, "merge conflict marker at line %lu", (unsigned long)line_no);
            }
            start = i + 1;
            line_no++;
        }
    }
}

/* ---- leak -------------------------------------------------------------------------------------- */

/* Written in pieces so this file never holds the text it refuses. */
static const char *const k_leak_words[] = {
    "/m" "nt/Dev", "/o" "pt/m" "o", "ab" "uservices", "ab" "ubox", "ab" "ustation", "mo" "-scrum", "git" "ea.",
};

static const char *const k_leak_dirs[] = {".a" "bu", ".g" "itea"};

static void gate_check_leak_path(gate_report *r, const char *path)
{
    size_t i;
    for (i = 0; i < sizeof k_leak_dirs / sizeof *k_leak_dirs; i++) {
        size_t n = strlen(k_leak_dirs[i]);
        const char *p = path;
        while ((p = strstr(p, k_leak_dirs[i])) != NULL) {
            int at_start = (p == path) || p[-1] == '/';
            int at_end = p[n] == '/' || p[n] == '\0';
            if (at_start && at_end) {
                gate_fail(r, "leak", path, "tracked private tooling path %s", k_leak_dirs[i]);
                return;
            }
            p++;
        }
    }
}

/* A house command word: "mo-" at a word start, lowercase letters, a space, then a capital letter. */
static const char *gate_find_house_command(const char *data, size_t len)
{
    size_t i;
    for (i = 0; i + 6 < len; i++) {
        if (data[i] == 'm' && data[i + 1] == 'o' && data[i + 2] == '-' && (i == 0 || !gate_is_alnum((unsigned char)data[i - 1]))) {
            size_t j = i + 3;
            while (j < len && data[j] >= 'a' && data[j] <= 'z') {
                j++;
            }
            if (j > i + 3 && j + 1 < len && data[j] == ' ' && data[j + 1] >= 'A' && data[j + 1] <= 'Z') {
                return data + i;
            }
        }
    }
    return NULL;
}

static void gate_check_leak_text(gate_report *r, const char *path, const char *data, size_t len, const gate_list *extra)
{
    size_t i;
    for (i = 0; i < sizeof k_leak_words / sizeof *k_leak_words; i++) {
        if (gate_find(data, len, k_leak_words[i])) {
            gate_fail(r, "leak", path, "private tooling text (%s)", k_leak_words[i]);
            return;
        }
    }
    for (i = 0; extra && i < extra->count; i++) {
        if (gate_find(data, len, extra->items[i])) {
            gate_fail(r, "leak", path, "refused text (%s)", extra->items[i]);
            return;
        }
    }
    if (gate_find_house_command(data, len)) {
        gate_fail(r, "leak", path, "private tooling command");
    }
}

/* ---- input ------------------------------------------------------------------------------------- */

static int gate_slurp(FILE *f, gate_buf *b)
{
    size_t cap = 4096;
    b->data = (char *)malloc(cap);
    b->len = 0;
    if (!b->data) {
        return 0;
    }
    for (;;) {
        size_t got;
        if (b->len == cap) {
            char *bigger = (char *)realloc(b->data, cap * 2);
            if (!bigger) {
                free(b->data);
                b->data = NULL;
                return 0;
            }
            b->data = bigger;
            cap *= 2;
        }
        got = fread(b->data + b->len, 1, cap - b->len, f);
        if (got == 0) {
            return !ferror(f);
        }
        b->len += got;
    }
}

static int gate_read_file(const char *path, gate_buf *b)
{
    FILE *f = fopen(path, "rb");
    int ok;
    if (!f) {
        return 0;
    }
    ok = gate_slurp(f, b);
    fclose(f);
    if (!ok && b->data) {
        free(b->data);
        b->data = NULL;
    }
    return ok;
}

static int gate_is_binary(const char *data, size_t len)
{
    return memchr(data, '\0', len) != NULL;
}

/* ---- run --------------------------------------------------------------------------------------- */

enum { CHECK_LANGUAGE = 1, CHECK_MARKDOWN = 2, CHECK_FORMAT = 4, CHECK_LEAK = 8, CHECK_COMMIT = 16 };

typedef struct {
    int checks;
    const char *root;
    const char *files;
    gate_list allow;
    gate_list md_exempt;
    gate_list skip;
    gate_list leak_words;
    gate_list message_files;
    gate_list revs;
} gate_options;

static int gate_list_add(gate_list *l, const char *item)
{
    const char **bigger = (const char **)realloc((void *)l->items, (l->count + 1) * sizeof *bigger);
    if (!bigger) {
        return 0;
    }
    l->items = bigger;
    l->items[l->count++] = item;
    return 1;
}

static int gate_path_allowed(const gate_list *allow, const char *path)
{
    size_t i;
    for (i = 0; i < allow->count; i++) {
        if (gate_starts_with(path, allow->items[i])) {
            return 1;
        }
    }
    return 0;
}

static int gate_md_exempt(const gate_list *ex, const char *path)
{
    size_t i;
    const char *base = gate_basename(path);
    for (i = 0; i < ex->count; i++) {
        if (gate_starts_with(base, ex->items[i])) {
            return 1;
        }
    }
    return 0;
}

/* Runs the file checks over one tracked path, reading it from the current directory. */
static int gate_check_file(gate_report *r, const gate_options *o, const char *path)
{
    gate_buf b = {NULL, 0};
    int checks = o->checks;
    if (gate_path_allowed(&o->skip, path)) {
        return 1;
    }
    if (checks & CHECK_LANGUAGE) {
        if (!gate_path_allowed(&o->allow, path)) {
            gate_check_language_path(r, path);
        }
    }
    if (checks & CHECK_LEAK) {
        gate_check_leak_path(r, path);
    }
    if (!(checks & (CHECK_LANGUAGE | CHECK_MARKDOWN | CHECK_FORMAT | CHECK_LEAK))) {
        return 1;
    }
    if (!gate_read_file(path, &b)) {
        return 1; /* a directory, a submodule or a path gone from the work tree */
    }
    if (!gate_is_binary(b.data, b.len)) {
        if ((checks & CHECK_LANGUAGE) && !gate_path_allowed(&o->allow, path)) {
            gate_check_language_text(r, path, b.data, b.len);
        }
        if ((checks & CHECK_MARKDOWN) && !gate_md_exempt(&o->md_exempt, path)) {
            gate_check_markdown(r, path, b.data, b.len);
        }
        if (checks & CHECK_FORMAT) {
            gate_check_format(r, path, b.data, b.len);
        }
        if (checks & CHECK_LEAK) {
            gate_check_leak_text(r, path, b.data, b.len, &o->leak_words);
        }
    }
    free(b.data);
    return 1;
}

static int gate_load_files(const gate_options *o, gate_buf *list)
{
    FILE *f;
    int ok;
    if (o->files) {
        f = fopen(o->files, "rb");
        if (!f) {
            fprintf(stderr, "gate: cannot read file list %s\n", o->files);
            return 0;
        }
        ok = gate_slurp(f, list);
        fclose(f);
        return ok;
    }
    f = gate_popen("git ls-files -z", "r");
    if (!f) {
        fprintf(stderr, "gate: cannot run git ls-files\n");
        return 0;
    }
    ok = gate_slurp(f, list);
    if (gate_pclose(f) != 0) {
        fprintf(stderr, "gate: git ls-files failed, run the gate inside a repository\n");
        free(list->data);
        return 0;
    }
    return ok;
}

static int gate_run_files(gate_report *r, const gate_options *o, size_t *seen)
{
    gate_buf list = {NULL, 0};
    size_t i, start = 0;
    if (!gate_load_files(o, &list)) {
        return 0;
    }
    for (i = 0; i <= list.len; i++) {
        if (i == list.len || list.data[i] == '\0' || list.data[i] == '\n') {
            size_t n = i - start;
            if (n > 0 && list.data[start + n - 1] == '\r') {
                n--;
            }
            if (n > 0) {
                char *path = (char *)malloc(n + 1);
                if (!path) {
                    free(list.data);
                    return 0;
                }
                memcpy(path, list.data + start, n);
                path[n] = '\0';
                gate_check_file(r, o, path);
                (*seen)++;
                free(path);
            }
            start = i + 1;
        }
    }
    free(list.data);
    return 1;
}

static int gate_rev_is_plain(const char *rev)
{
    const char *p;
    if (rev[0] == '\0' || rev[0] == '-') {
        return 0;
    }
    for (p = rev; *p; p++) {
        if (!gate_is_alnum((unsigned char)*p) && !strchr("._/^~@{}-", *p)) {
            return 0;
        }
    }
    return 1;
}

static int gate_run_commits(gate_report *r, const gate_options *o)
{
    size_t i;
    for (i = 0; i < o->message_files.count; i++) {
        gate_buf b = {NULL, 0};
        if (!gate_read_file(o->message_files.items[i], &b)) {
            fprintf(stderr, "gate: cannot read %s\n", o->message_files.items[i]);
            return 0;
        }
        gate_check_message(r, o->message_files.items[i], b.data, b.len);
        free(b.data);
    }
    for (i = 0; i < o->revs.count; i++) {
        gate_buf b = {NULL, 0};
        FILE *f;
        char *cmd;
        size_t n;
        if (!gate_rev_is_plain(o->revs.items[i])) {
            fprintf(stderr, "gate: refused revision %s\n", o->revs.items[i]);
            return 0;
        }
        n = strlen(o->revs.items[i]) + 32;
        cmd = (char *)malloc(n);
        if (!cmd) {
            return 0;
        }
        snprintf(cmd, n, "git log -1 --format=%%B %s", o->revs.items[i]);
        f = gate_popen(cmd, "r");
        free(cmd);
        if (!f || !gate_slurp(f, &b)) {
            fprintf(stderr, "gate: cannot read commit %s\n", o->revs.items[i]);
            if (f) {
                gate_pclose(f);
            }
            return 0;
        }
        if (gate_pclose(f) != 0) {
            fprintf(stderr, "gate: unknown commit %s\n", o->revs.items[i]);
            free(b.data);
            return 0;
        }
        gate_check_message(r, o->revs.items[i], b.data, b.len);
        free(b.data);
    }
    return 1;
}

static int gate_check_by_name(const char *name)
{
    if (strcmp(name, "language") == 0) {
        return CHECK_LANGUAGE;
    }
    if (strcmp(name, "markdown") == 0) {
        return CHECK_MARKDOWN;
    }
    if (strcmp(name, "format") == 0) {
        return CHECK_FORMAT;
    }
    if (strcmp(name, "leak") == 0) {
        return CHECK_LEAK;
    }
    if (strcmp(name, "commit") == 0) {
        return CHECK_COMMIT;
    }
    if (strcmp(name, "all") == 0) {
        return CHECK_LANGUAGE | CHECK_MARKDOWN | CHECK_FORMAT | CHECK_LEAK;
    }
    return 0;
}

static int gate_usage(void)
{
    fprintf(stderr,
            "usage: shimmy_gate <language|markdown|format|leak|commit|all>... [--root DIR] [--files FILE]\n"
            "       [--allow PREFIX] [--skip PREFIX] [--md-exempt PREFIX] [--leak-word TEXT] [--message-file FILE] [--rev REV]\n");
    return 2;
}

static int gate_parse(int argc, char **argv, gate_options *o)
{
    int i;
    memset(o, 0, sizeof *o);
    for (i = 1; i < argc; i++) {
        const char *a = argv[i];
        gate_list *target = NULL;
        if (strcmp(a, "--root") == 0 || strcmp(a, "--files") == 0) {
            if (i + 1 >= argc) {
                return 0;
            }
            if (a[2] == 'r') {
                o->root = argv[++i];
            } else {
                o->files = argv[++i];
            }
            continue;
        }
        if (strcmp(a, "--allow") == 0) {
            target = &o->allow;
        } else if (strcmp(a, "--skip") == 0) {
            target = &o->skip;
        } else if (strcmp(a, "--md-exempt") == 0) {
            target = &o->md_exempt;
        } else if (strcmp(a, "--leak-word") == 0) {
            target = &o->leak_words;
        } else if (strcmp(a, "--message-file") == 0) {
            target = &o->message_files;
            o->checks |= CHECK_COMMIT;
        } else if (strcmp(a, "--rev") == 0) {
            target = &o->revs;
            o->checks |= CHECK_COMMIT;
        }
        if (target) {
            if (i + 1 >= argc || !gate_list_add(target, argv[i + 1])) {
                return 0;
            }
            i++;
            continue;
        }
        if (gate_check_by_name(a)) {
            o->checks |= gate_check_by_name(a);
            continue;
        }
        return 0;
    }
    return o->checks != 0;
}

static void gate_free_options(gate_options *o)
{
    free((void *)o->allow.items);
    free((void *)o->md_exempt.items);
    free((void *)o->skip.items);
    free((void *)o->leak_words.items);
    free((void *)o->message_files.items);
    free((void *)o->revs.items);
}

static int gate_main(int argc, char **argv)
{
    gate_options o;
    gate_report r;
    size_t seen = 0;
    int status = 0;
    r.out = stderr;
    r.failures = 0;
    if (!gate_parse(argc, argv, &o)) {
        gate_free_options(&o);
        return gate_usage();
    }
    if (o.root && gate_chdir(o.root) != 0) {
        fprintf(stderr, "gate: cannot enter %s\n", o.root);
        status = 2;
    }
    if (status == 0 && (o.checks & (CHECK_LANGUAGE | CHECK_MARKDOWN | CHECK_FORMAT | CHECK_LEAK)) &&
        !gate_run_files(&r, &o, &seen)) {
        status = 2;
    }
    if (status == 0 && (o.checks & CHECK_COMMIT) && !gate_run_commits(&r, &o)) {
        status = 2;
    }
    gate_free_options(&o);
    if (status != 0) {
        return status;
    }
    if (r.failures > 0) {
        fprintf(stderr, "gate: failed, %d problem%s\n", r.failures, r.failures == 1 ? "" : "s");
        return 1;
    }
    printf("gate: ok (%lu files)\n", (unsigned long)seen);
    return 0;
}

#if !defined(SHIMMY_GATE_NO_MAIN)
int main(int argc, char **argv)
{
    return gate_main(argc, argv);
}
#endif
