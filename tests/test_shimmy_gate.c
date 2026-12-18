/* SPDX-License-Identifier: MIT */
/* Unit tests for tools/shimmy_gate.c: every check passes on clean input and fails cleanly on bad input. */
#define SHIMMY_GATE_NO_MAIN 1
#include "../tools/shimmy_gate.c"

static int g_failures;
static int g_checks;

static void check(int cond, const char *what)
{
    g_checks++;
    if (!cond) {
        g_failures++;
        fprintf(stderr, "FAIL: %s\n", what);
    }
}

/* Runs one check function into a scratch stream, returns the failure count and keeps the text. */
static char g_text[4096];

static gate_report begin(FILE **f)
{
    gate_report r;
    *f = fopen("shimmy_gate_t_out.txt", "w+b"); /* tmpfile() needs a privileged root folder on Windows */
    if (!*f) {
        fprintf(stderr, "cannot create the scratch report\n");
        exit(1);
    }
    r.out = *f;
    r.failures = 0;
    return r;
}

static int finish(FILE *f, gate_report *r)
{
    size_t n;
    rewind(f);
    n = fread(g_text, 1, sizeof g_text - 1, f);
    g_text[n] = '\0';
    fclose(f);
    remove("shimmy_gate_t_out.txt");
    return r->failures;
}

static int lang_path(const char *path)
{
    FILE *f;
    gate_report r = begin(&f);
    gate_check_language_path(&r, path);
    return finish(f, &r);
}

static int lang_text(const char *text)
{
    FILE *f;
    gate_report r = begin(&f);
    gate_check_language_text(&r, "x", text, strlen(text));
    return finish(f, &r);
}

static int message(const char *text)
{
    FILE *f;
    gate_report r = begin(&f);
    gate_check_message(&r, "msg", text, strlen(text));
    return finish(f, &r);
}

static int markdown(const char *path, const char *data, size_t len)
{
    FILE *f;
    gate_report r = begin(&f);
    gate_check_markdown(&r, path, data, len);
    return finish(f, &r);
}

static int format(const char *path, const char *text)
{
    FILE *f;
    gate_report r = begin(&f);
    gate_check_format(&r, path, text, strlen(text));
    return finish(f, &r);
}

static int leak_text(const char *text, const gate_list *extra)
{
    FILE *f;
    gate_report r = begin(&f);
    gate_check_leak_text(&r, "x", text, strlen(text), extra);
    return finish(f, &r);
}

static int leak_path(const char *path)
{
    FILE *f;
    gate_report r = begin(&f);
    gate_check_leak_path(&r, path);
    return finish(f, &r);
}

/* A markdown body of n short lines. */
static char *lines_of(size_t n, const char *line)
{
    size_t each = strlen(line) + 1, i;
    char *s = (char *)malloc(n * each + 1);
    for (i = 0; i < n; i++) {
        memcpy(s + i * each, line, each - 1);
        s[i * each + each - 1] = '\n';
    }
    s[n * each] = '\0';
    return s;
}

static void test_language(void)
{
    static const char *const bad[] = {"a.py", "src/B.JAVA", "x.js", "x.mjs", "x.ts", "x.tsx", "x.go", "x.rs",
                                      "x.rb", "x.kt", "x.gradle", "a/b/ruff.toml", "pyproject.toml"};
    static const char *const good[] = {"a.c", "a.h", "a.cpp", "CMakeLists.txt", "x.cmake", "x.sh", "x.md", "pyx.c",
                                       "jsx_notes.txt", "Makefile"};
    size_t i;
    for (i = 0; i < sizeof bad / sizeof *bad; i++) {
        check(lang_path(bad[i]) == 1, bad[i]);
        check(strstr(g_text, "foreign language") != NULL, "language message names the problem");
    }
    for (i = 0; i < sizeof good / sizeof *good; i++) {
        check(lang_path(good[i]) == 0, good[i]);
    }
    check(lang_text("#!/usr/bin/env python3\nprint(1)\n") == 1, "python env shebang");
    check(lang_text("#!/usr/bin/python\n") == 1, "python path shebang");
    check(lang_text("#!/usr/bin/env node\n") == 1, "node shebang");
    check(lang_text("#!/usr/bin/perl -w\n") == 1, "perl shebang");
    check(lang_text("#!/bin/sh\necho python\n") == 0, "sh shebang passes");
    check(lang_text("#!/usr/bin/env bash\n") == 0, "bash shebang passes");
    check(lang_text("#!/usr/bin/env nodemon_not\n") == 0, "a longer word is not an interpreter");
    check(lang_text("int main(void);\n") == 0, "no shebang passes");
    check(lang_text("") == 0, "empty passes");
}

static void test_commit(void)
{
    char long80[96], long81[96];
    memset(long80, 'a', 80);
    long80[80] = '\0';
    memset(long81, 'a', 81);
    long81[81] = '\0';
    check(message("add the gate tool\n") == 0, "plain lowercase line passes");
    check(message("add the gate tool") == 0, "no final newline passes");
    check(message("fix(gate): keep 80 chars\n") == 0, "type and scope lowercase passes");
    check(message(long80) == 0, "80 characters pass");
    check(message(long81) == 1, "81 characters fail");
    check(strstr(g_text, "at most 80") != NULL, "length message");
    check(message("Add the gate tool\n") == 1, "uppercase fails");
    check(strstr(g_text, "lowercase") != NULL, "uppercase message");
    check(message("add one\n\nbody line\n") == 1, "body fails");
    check(message("add one\nsecond\n") == 1, "second line fails");
    check(strstr(g_text, "more than one line") != NULL, "body message");
    check(message("wip: halfway\n") == 1, "wip colon fails");
    check(message("wip\n") == 1, "bare wip fails");
    check(message("wip(gate) halfway\n") == 1, "wip scope fails");
    check(message("wipe the cache\n") == 0, "word starting with wip passes");
    check(message("fixup! add\n") == 1, "fixup fails");
    check(message("squash! add\n") == 1, "squash fails");
    check(message("") == 1, "empty fails");
    check(message("\n\n  \n") == 1, "blank fails");
    check(strstr(g_text, "empty") != NULL, "empty message");
    check(message(" add one\n") == 1, "leading blank fails");
}

static void test_markdown(void)
{
    char *ok, *many, *mid, *big;
    size_t n;
    ok = lines_of(80, "- item");
    check(markdown("README.md", ok, strlen(ok)) == 0, "README at 80 lines passes");
    free(ok);
    many = lines_of(81, "-");
    check(markdown("README.md", many, strlen(many)) == 1, "README at 81 lines fails");
    check(strstr(g_text, "81 lines") != NULL, "README line message");
    free(many);
    big = (char *)malloc(4097);
    memset(big, 'a', 4096);
    big[4096] = '\n';
    check(markdown("README.md", big, 4096) == 0, "README at 4096 bytes passes (one line)");
    check(markdown("README.md", big, 4097) == 1, "README at 4097 bytes fails");
    check(strstr(g_text, "4097 bytes") != NULL, "README byte message");
    free(big);
    mid = lines_of(150, "text");
    check(markdown("docs/a.md", mid, strlen(mid)) == 0, "other md at 150 lines passes");
    free(mid);
    mid = lines_of(151, "t");
    check(markdown("docs/a.md", mid, strlen(mid)) == 1, "other md at 151 lines fails");
    free(mid);
    big = (char *)malloc(8194);
    memset(big, 'a', 8193);
    big[8193] = '\n';
    check(markdown("docs/a.md", big, 8192) == 0, "other md at 8192 bytes passes");
    check(markdown("docs/a.md", big, 8193) == 1, "other md at 8193 bytes fails");
    free(big);
    n = 0;
    check(markdown("src/a.c", "x", n + 1) == 0, "non markdown is skipped");
    ok = "# Title\n\n| a | b |\n|---|---|\n";
    check(markdown("README.md", ok, strlen(ok)) == 1, "README pipe table fails");
    check(strstr(g_text, "pipe table at line 3") != NULL, "pipe table message");
    check(markdown("docs/a.md", ok, strlen(ok)) == 0, "pipe table in other md passes");
    ok = "# Title\n\nUse a | b in prose.\n- one\n";
    check(markdown("README.md", ok, strlen(ok)) == 0, "a lone pipe in prose passes");
    check(markdown("", "", 0) == 0, "empty path passes");
}

static void test_format(void)
{
    check(format("a.c", "int x;\n") == 0, "clean c passes");
    check(format("a.c", "int x;") == 1, "missing final newline fails");
    check(strstr(g_text, "no newline") != NULL, "newline message");
    check(format("a.c", "int x; \n") == 1, "trailing space fails");
    check(strstr(g_text, "trailing blank at line 1") != NULL, "blank message");
    check(format("a.c", "int x;\t\n") == 1, "trailing tab fails");
    check(format("a.c", "int x;\r\n") == 1, "CRLF fails");
    check(strstr(g_text, "carriage return") != NULL, "CR message");
    check(format("a.c", "int x;\n<<<<<<< head\nint y;\n") == 1, "conflict marker fails");
    check(strstr(g_text, "conflict marker at line 2") != NULL, "marker message");
    check(format("a.c", "x\n>>>>>>> other\n") == 1, "closing marker fails");
    check(format("a.png", "no \r\n newline") == 0, "unlisted extension is skipped");
    check(format("CMakeLists.txt", "project(x) \n") == 1, "CMakeLists is checked");
    check(format("a.md", "line with break  \n") == 0, "markdown trailing blanks pass");
    check(format("a.md", "text\n") == 0, "clean markdown passes");
    check(format("a.sh", "") == 0, "empty file passes");
}

static void test_leak(void)
{
    char path[64], text[128], cmd[64];
    gate_list extra;
    const char *extra_items[1];
    snprintf(path, sizeof path, "%s%s/Rules.md", "x/.a", "bu");
    check(leak_path(path) == 1, "private tooling dir fails");
    snprintf(path, sizeof path, "%s%s/ci.yml", ".git", "ea/workflows");
    check(leak_path(path) == 1, "private workflow dir fails");
    check(leak_path("src/abu.c") == 0, "similar file name passes");
    check(leak_path("docs/a.abu.txt") == 0, "dot name inside a file name passes");
    check(leak_path(".github/workflows/ci.yml") == 0, "public workflow dir passes");

    snprintf(text, sizeof text, "open %s%s/x\n", "/m", "nt/DeveloperWorkspace");
    check(leak_text(text, NULL) == 1, "house path fails");
    check(strstr(g_text, "private tooling text") != NULL, "house path message");
    snprintf(text, sizeof text, "see https://files.%s%s.ca\n", "ab", "uservices");
    check(leak_text(text, NULL) == 1, "house host fails");
    snprintf(text, sizeof text, "run %s%s Admission Invoke\n", "mo", "-host");
    check(leak_text(text, NULL) == 1, "house command fails");
    check(strstr(g_text, "private tooling command") != NULL, "house command message");
    snprintf(cmd, sizeof cmd, "%s%s Ticket List", "mo", "-anything");
    check(leak_text(cmd, NULL) == 1, "any house command fails");
    check(leak_text("memo-text and a mo-style word\n", NULL) == 0, "similar prose passes");
    check(leak_text("int main(void) { return 0; }\n", NULL) == 0, "plain source passes");
    check(leak_text("", NULL) == 0, "empty passes");

    extra_items[0] = "forbidden-word";
    extra.items = extra_items;
    extra.count = 1;
    check(leak_text("has forbidden-word inside\n", &extra) == 1, "extra word fails");
    check(strstr(g_text, "forbidden-word") != NULL, "extra word message");
    check(leak_text("clean\n", &extra) == 0, "extra word absent passes");
}

static int write_file(const char *path, const char *text)
{
    FILE *f = fopen(path, "wb");
    if (!f) {
        return 0;
    }
    fputs(text, f);
    fclose(f);
    return 1;
}

/* The whole tool over a file list: parse options, read files, report and set the status. */
static void test_run(void)
{
    char *argv_ok[] = {"gate", "all", "--files", "shimmy_gate_t_list.txt", "--allow", "shimmy_gate_t_allowed"};
    char *argv_skip[] = {"gate", "all", "--files", "shimmy_gate_t_list.txt", "--skip", "shimmy_gate_t_bad"};
    char *argv_skip_other[] = {"gate", "all", "--files", "shimmy_gate_t_list.txt", "--skip", "elsewhere/"};
    char *argv_bad[] ={"gate", "all", "--files", "shimmy_gate_t_list.txt"};
    char *argv_none[] = {"gate", "bogus"};
    char *argv_bare[] = {"gate"};
    char *argv_msg[] = {"gate", "commit", "--message-file", "shimmy_gate_t_msg.txt"};
    char *argv_rev[] = {"gate", "commit", "--rev", "-x"};
    char *argv_missing[] = {"gate", "all", "--files", "shimmy_gate_t_nolist.txt"};
    char *argv_open[] = {"gate", "all", "--files"};

    check(write_file("shimmy_gate_t_ok.c", "int x;\n") != 0, "write ok file");
    check(write_file("shimmy_gate_t_list.txt", "shimmy_gate_t_ok.c\nshimmy_gate_t_gone.c\n") != 0, "write list");
    check(gate_main(6, argv_ok) == 0, "clean list passes");
    check(gate_main(4, argv_bad) == 0, "clean list passes without allow");

    check(write_file("shimmy_gate_t_bad.c", "int x; \n") != 0, "write bad file");
    check(write_file("shimmy_gate_t_list.txt", "shimmy_gate_t_ok.c\nshimmy_gate_t_bad.c\n") != 0, "write list");
    check(gate_main(4, argv_bad) == 1, "bad file fails the run");
    check(gate_main(6, argv_ok) == 1, "allow of another prefix still fails");
    check(gate_main(6, argv_skip) == 0, "skip of the bad file passes the run");
    check(gate_main(6, argv_skip_other) == 1, "skip of another prefix still fails");

    check(write_file("shimmy_gate_t_list.txt", "shimmy_gate_t_allowed.py\n") != 0, "write list");
    check(write_file("shimmy_gate_t_allowed.py", "x = 1\n") != 0, "write py");
    check(gate_main(4, argv_bad) == 1, "py file fails");
    check(gate_main(6, argv_ok) == 0, "py file under allow passes");

    check(write_file("shimmy_gate_t_msg.txt", "add one thing\n") != 0, "write msg");
    check(gate_main(4, argv_msg) == 0, "good message file passes");
    check(write_file("shimmy_gate_t_msg.txt", "Add One\n\nbody\n") != 0, "write bad msg");
    check(gate_main(4, argv_msg) == 1, "bad message file fails");

    check(gate_main(2, argv_none) == 2, "unknown check is a usage error");
    check(gate_main(1, argv_bare) == 2, "no check is a usage error");
    check(gate_main(3, argv_open) == 2, "option without value is a usage error");
    check(gate_main(4, argv_missing) == 2, "missing list is an input error");
    check(gate_main(4, argv_rev) == 2, "option shaped revision is refused");

    remove("shimmy_gate_t_ok.c");
    remove("shimmy_gate_t_bad.c");
    remove("shimmy_gate_t_allowed.py");
    remove("shimmy_gate_t_list.txt");
    remove("shimmy_gate_t_msg.txt");
}

int main(void)
{
    test_language();
    test_commit();
    test_markdown();
    test_format();
    test_leak();
    test_run();
    if (g_failures) {
        fprintf(stderr, "test_shimmy_gate: %d of %d checks failed\n", g_failures, g_checks);
        return 1;
    }
    printf("test_shimmy_gate: %d checks passed\n", g_checks);
    return 0;
}
