/* SPDX-License-Identifier: MIT */
/* The release standard over project trees in memory. */

#include "memfs.h"
#include "must_format.h"
#include "shimmy_fs.h"
#include "shimmy_standard.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(expr)                                                                                \
    do {                                                                                           \
        if (!(expr)) {                                                                             \
            (void)fprintf(stderr, "%d failed %s\n%s", __LINE__, #expr, g_log);                      \
            exit(1);                                                                               \
        }                                                                                          \
    } while (0)

#define ROOT MEMFS_ROOT "/game"

static char g_log[8192];

/** Appends one finding to the log as path, rule and message. */
static void keep(const char *path, const char *rule, const char *message, void *userdata)
{
    (void)userdata;
    size_t used = strlen(g_log);
    must_format(g_log + used, sizeof g_log - used, "%s: %s: %s\n", path, rule, message);
}

/** Checks the tree and returns the number of findings. */
static size_t run(void)
{
    size_t findings = 0;
    g_log[0] = '\0';
    CHECK(shimmy_standard_check(ROOT, keep, NULL, &findings));
    return findings;
}

/** Tells whether the only finding starts with the text. */
static bool only(const char *start)
{
    return run() == 1 && strncmp(g_log, start, strlen(start)) == 0;
}

/** Makes every folder of a path below the root. */
static void folders(const char *rel)
{
    char path[512];
    must_format(path, sizeof path, "%s/%s", ROOT, rel);
    for (char *slash = strchr(path + strlen(ROOT) + 1, '/'); slash; slash = strchr(slash + 1, '/')) {
        *slash = '\0';
        CHECK(shimmy_fs_make_dir(path) == 0);
        *slash = '/';
    }
}

/** Writes one file of the project. */
static void put(const char *rel, const char *text)
{
    char path[512];
    char err[128];
    folders(rel);
    must_format(path, sizeof path, "%s/%s", ROOT, rel);
    CHECK(shimmy_fs_write(path, text, strlen(text), err, sizeof err));
}

#define WORKFLOW                                                                                   \
    "cp Game-Windows-Installer.exe Game-Windows-Portable.zip dist/\n"                              \
    "cp Game-Linux-Installer.run Game-Linux-Portable.tar.gz Game-Android-Installer.apk dist/\n"    \
    "sha256sum dist/* > SHA256SUMS\n"                                                              \
    "tool release scan dist\n"                                                                     \
    "uses: actions/attest-build-provenance@v2\n"
#define PACKAGING "include(ShimmyPortableArchive.cmake)\n"

/** A tree that holds every rule. */
static void seed(void)
{
    memfs_start();
    CHECK(shimmy_fs_make_dir(ROOT) == 0);
    put(".github/workflows/release.yml", WORKFLOW);
    put("packaging/build.cmake", PACKAGING);
    put("shim/main.c", "int main(void) { return 0; }\n");
    put("README.md", "# Game\n\nA game.\n");
}

/** A tree with packs that holds every rule. */
static void seed_packs(void)
{
    seed();
    put("packaging/install-manifest.json", "{\"pack_schema_version\": 3, \"user_bucket\": \"user\"}");
    put("packs/base/pack.toml", "edition = \"us\"\n");
    put("shim/packs.c", "int v = pack_schema_version;\n");
}

/** Frees the tree of a case. */
static void done(void)
{
    memfs_stop();
}

static void clean_trees(void)
{
    seed();
    CHECK(run() == 0);
    done();
    seed_packs();
    CHECK(run() == 0);
    done();
}

static void missing_root(void)
{
    size_t findings = 0;
    memfs_start();
    CHECK(!shimmy_standard_check(ROOT, keep, NULL, &findings));
    done();
}

static void empty_tree(void)
{
    memfs_start();
    CHECK(shimmy_fs_make_dir(ROOT) == 0);
    /* no workflow, 5 files and checksums, scan, attestation and marker */
    CHECK(run() == 10);
    CHECK(strstr(g_log, "release.installer: no release workflow found"));
    CHECK(!strstr(g_log, "release.first-run"));
    done();
}

/** Replaces the workflow and expects one finding of a rule. */
static void one_step_missing(const char *step, const char *rule)
{
    char flow[sizeof WORKFLOW];
    char expected[128];
    memcpy(flow, WORKFLOW, sizeof WORKFLOW);
    char *at = strstr(flow, step);
    CHECK(at);
    *at = '_';
    seed();
    put(".github/workflows/release.yml", flow);
    must_format(expected, sizeof expected, ".github/workflows: %s", rule);
    CHECK(only(expected));
    done();
}

static void workflow_steps(void)
{
    one_step_missing("Installer.exe", "release.installer");
    one_step_missing("Installer.run", "release.installer");
    one_step_missing("Installer.apk", "release.installer");
    one_step_missing("Portable.zip", "release.portable");
    one_step_missing("Portable.tar.gz", "release.portable");
    one_step_missing("SHA256SUMS", "release.checksums");
    one_step_missing("release scan", "release.scan");
    one_step_missing("attest-build", "release.attest");
}

static void marker(void)
{
    seed();
    put("packaging/build.cmake", "file(WRITE portable.txt marker)\n");
    CHECK(run() == 0);
    put("packaging/build.cmake", "message(done)\n");
    CHECK(only("packaging: release.marker"));
    done();
}

static void skipped_folders(void)
{
    seed();
    put(".scratch/big.md", "a \xc2\xb7 b\n");
    put("build-release/big.md", "a \xc2\xb7 b\n");
    put("node_modules/big.md", "a \xc2\xb7 b\n");
    CHECK(run() == 0);
    done();
}

/** Writes a file of count lines. */
static void put_lines(const char *rel, size_t count)
{
    char text[1024] = "";
    for (size_t i = 0; i < count; ++i) {
        text[2 * i] = 'x';
        text[2 * i + 1] = '\n';
    }
    put(rel, text);
}

static void markdown_bounds(void)
{
    seed();
    put_lines("README.md", 80);
    put_lines("docs/Edge.md", 150);
    CHECK(run() == 0);
    put_lines("README.md", 81);
    CHECK(only("README.md: release.markdown: 81 lines, the bound is 80"));
    put("README.md", "| a |\n");
    CHECK(only("README.md: release.markdown: the README holds a pipe table"));
    put("README.md", "# Game\n");
    put_lines("docs/Edge.md", 151);
    CHECK(only("docs/Edge.md: release.markdown: 151 lines"));
    put("docs/Edge.md", "a \xc2\xb7 b\n");
    CHECK(only("docs/Edge.md: release.markdown: a middle dot"));
    done();
}

static void pack_folder_alone(void)
{
    seed();
    folders("packs/base/x");
    CHECK(run() == 3);
    CHECK(strstr(g_log, "packaging: release.install-manifest: no install-manifest file"));
    CHECK(strstr(g_log, "src: release.install-manifest: no source reads"));
    CHECK(strstr(g_log, "packs/base: release.pack-edition: the pack has no manifest"));
    done();
}

static void manifest_keys(void)
{
    seed_packs();
    put("packaging/install-manifest.json", "{\"user_bucket\": \"user\"}");
    CHECK(only("install-manifest: release.install-manifest: pack_schema_version is not set"));
    put("packaging/install-manifest.json", "{\"pack_schema_version\": 3}");
    CHECK(only("install-manifest: release.user-bucket"));
    done();
}

static void pack_editions(void)
{
    seed_packs();
    put("packs/base/pack.toml", "name = \"base\"\n");
    CHECK(only("packs/base: release.pack-edition: the manifest has no edition key"));
    put("packs/base/pack.json", "{\n  \"edition\": \"us\"\n}\n");
    CHECK(run() == 0);
    done();
}

static void user_bucket_removal(void)
{
    static const char *const commands[] = {"rm -rf $PREFIX/user\n", "file(REMOVE_RECURSE ${dir}/user)\n",
                                           "shutil.rmtree(user)\n"};
    for (size_t i = 0; i < sizeof commands / sizeof commands[0]; ++i) {
        seed_packs();
        put("packaging/clean.sh", commands[i]);
        CHECK(only("packaging:"));
        CHECK(strstr(g_log, "release.user-bucket"));
        done();
    }
}

static void legacy_words(void)
{
    static const char *const words[] = {"legacy", "Fallback", "compat", "deprecated"};
    for (size_t i = 0; i < sizeof words / sizeof words[0]; ++i) {
        char source[128];
        must_format(source, sizeof source, "int v = pack_schema_version;\n/* pack %s path */\n", words[i]);
        seed_packs();
        put("shim/packs.c", source);
        CHECK(only("shim/packs.c:2: release.legacy-fallback"));
        done();
    }
}

static void hotkeys(void)
{
    static const char *const lines[] = {"int k = SDLK_F1;",  "int k = GLFW_KEY_F1;", "int k = SDL_SCANCODE_F1;",
                                        "k = \"F1\";",       "/* L1 + R1 menu */",   "int k = L1+R1;"};
    for (size_t i = 0; i < sizeof lines / sizeof lines[0]; ++i) {
        char source[128];
        must_format(source, sizeof source, "/* input */\n%s\n", lines[i]);
        seed();
        put("shim/input.c", source);
        CHECK(only("shim/input.c:2: release.hotkey"));
        done();
    }
    seed();
    put("shim/input.c", "int k = SDLK_F11 + SDLK_F10;\n");
    CHECK(run() == 0);
    done();
}

static void toolkit_names(void)
{
    static const char *const names[] = {"Shimmy", "CakeUnbake", "shimmy"};
    for (size_t i = 0; i < sizeof names / sizeof names[0]; ++i) {
        char source[128];
        char expected[128];
        must_format(source, sizeof source, "void Draw(void) {\n    Text(\"Powered by %s\");\n}\n", names[i]);
        must_format(expected, sizeof expected, "shim/menu.c:2: release.ui-leak: the internal name %s is", names[i]);
        seed();
        put("shim/menu.c", source);
        CHECK(only(expected));
        done();
    }
}

static void paths_and_includes_are_no_ui_strings(void)
{
    seed();
    put("shim/menu.c", "#include \"shimmy_paths.h\"\nvoid Draw(void) {\n    Text(\"Shimmy\");\n"
                       "    Load(\"shimmy_cache/x\");\n}\n");
    CHECK(only("shim/menu.c:3: release.ui-leak"));
    done();
}

int main(void)
{
    clean_trees();
    missing_root();
    empty_tree();
    workflow_steps();
    marker();
    skipped_folders();
    markdown_bounds();
    pack_folder_alone();
    manifest_keys();
    pack_editions();
    user_bucket_removal();
    legacy_words();
    hotkeys();
    toolkit_names();
    paths_and_includes_are_no_ui_strings();
    return 0;
}
