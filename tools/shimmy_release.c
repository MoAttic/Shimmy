/* SPDX-License-Identifier: MIT */
/* The release helper for build scripts.
 *
 *   shimmy_release name PRODUCT VERSION PLATFORM [ARCH] KIND EXT  print the canonical file name
 *   shimmy_release check NAME...                                  validate file names, exit 1 on the first refusal
 *   shimmy_release glob PLATFORM [ARCH] KIND EXT                  print the launcher glob for one kind of file
 *   shimmy_release sums FILE...                                   print SHA256SUMS lines
 *   shimmy_release verify KIND RECEIPT FILE...                    verify a receipt, exit 1 on a refusal
 *   shimmy_release table KIND RECEIPT BADGE_URL FILE...           verify a receipt, print the scan table
 *   shimmy_release standard DIR                                   check a project against the release standard
 *
 * KIND is yarax for a YARA-X scan receipt or attestation for a GitHub Artifact Attestations receipt.
 * PLATFORM is windows, linux or android. ARCH is x86_64 (default), x86, arm64, armv7 or universal.
 * KIND is installer or portable. EXT is exe, zip, run, tar.gz, AppImage or apk. The scan table holds
 * file names as plain code, a Clean badge image with no link, and SHA-256 hashes. */

#include "shimmy/release.h"
#include "shimmy_standard.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int usage(void)
{
    (void)fputs("usage: shimmy_release name PRODUCT VERSION PLATFORM [ARCH] KIND EXT\n"
                "       shimmy_release check NAME...\n"
                "       shimmy_release glob PLATFORM [ARCH] KIND EXT\n"
                "       shimmy_release sums FILE...\n"
                "       shimmy_release verify KIND RECEIPT FILE...\n"
                "       shimmy_release table KIND RECEIPT BADGE_URL FILE...\n"
                "       shimmy_release standard DIR\n",
                stderr);
    return 2;
}

static bool pick(const char *text, const char *const *names, int count, int *value)
{
    for (int i = 0; i < count; ++i) {
        if (strcmp(text, names[i]) == 0) {
            *value = i;
            return true;
        }
    }
    return false;
}

static bool read_platform(const char *text, ShimmyReleasePlatform *out)
{
    static const char *const names[] = {"windows", "linux", "android"};
    int v;
    if (!pick(text, names, 3, &v)) {
        return false;
    }
    *out = (ShimmyReleasePlatform)v;
    return true;
}

static bool read_arch(const char *text, ShimmyReleaseArch *out)
{
    if (strcmp(text, "x86_64") == 0 || strcmp(text, "x64") == 0 || strcmp(text, "amd64") == 0) {
        *out = SHIMMY_REL_X86_64;
        return true;
    }
    if (strcmp(text, "x86") == 0 || strcmp(text, "i386") == 0 || strcmp(text, "i686") == 0 ||
        strcmp(text, "win32") == 0) {
        *out = SHIMMY_REL_X86;
        return true;
    }
    if (strcmp(text, "arm64") == 0 || strcmp(text, "aarch64") == 0) {
        *out = SHIMMY_REL_ARM64;
        return true;
    }
    if (strcmp(text, "armv7") == 0 || strcmp(text, "armhf") == 0 || strcmp(text, "arm") == 0) {
        *out = SHIMMY_REL_ARMV7;
        return true;
    }
    if (strcmp(text, "universal") == 0 || strcmp(text, "Universal") == 0) {
        *out = SHIMMY_REL_UNIVERSAL;
        return true;
    }
    return false;
}

static bool read_kind(const char *text, ShimmyReleaseKind *out)
{
    static const char *const names[] = {"installer", "portable"};
    int v;
    if (!pick(text, names, 2, &v)) {
        return false;
    }
    *out = (ShimmyReleaseKind)v;
    return true;
}

static bool read_ext(const char *text, ShimmyReleaseExt *out)
{
    static const char *const names[] = {"exe", "zip", "run", "tar.gz", "AppImage", "apk"};
    int v;
    if (!pick(text, names, 6, &v)) {
        return false;
    }
    *out = (ShimmyReleaseExt)v;
    return true;
}

static _Noreturn void out_of_memory(void)
{
    (void)fputs("out of memory\n", stderr);
    exit(1);
}

/* Room for text from a writer that follows snprintf: measure, then write. NULL when the writer refused. */
static char *measured(size_t need)
{
    if (!need) {
        return NULL;
    }
    char *text = (char *)malloc(need + 1);
    if (!text) {
        out_of_memory();
    }
    return text;
}

/* PLATFORM [ARCH] KIND EXT, the words that name and glob share. */
typedef struct {
    ShimmyReleasePlatform platform;
    ShimmyReleaseArch arch;
    ShimmyReleaseKind kind;
    ShimmyReleaseExt ext;
} FileTraits;

static bool read_traits(int argc, char **argv, FileTraits *out)
{
    bool has_arch = argc == 4;
    char **tail = argv + (has_arch ? 2 : 1);
    out->arch = SHIMMY_REL_X86_64;
    return read_platform(argv[0], &out->platform) && (!has_arch || read_arch(argv[1], &out->arch)) &&
           read_kind(tail[0], &out->kind) && read_ext(tail[1], &out->ext);
}

static int cmd_name(int argc, char **argv)
{
    FileTraits t;
    ShimmyReleaseError error;
    if (!read_traits(argc - 2, argv + 2, &t)) {
        return usage();
    }
    size_t need = shimmy_release_make(argv[0], argv[1], t.platform, t.arch, t.kind, t.ext, NULL, 0, &error);
    char *text = measured(need);
    if (!text) {
        (void)fprintf(stderr, "refused: %s\n", shimmy_release_error_text(error));
        return 1;
    }
    shimmy_release_make(argv[0], argv[1], t.platform, t.arch, t.kind, t.ext, text, need + 1, &error);
    puts(text);
    free(text);
    return 0;
}

static int cmd_check(size_t count, char **names)
{
    for (size_t i = 0; i < count; ++i) {
        ShimmyReleaseName parsed;
        ShimmyReleaseError error = shimmy_release_parse(names[i], &parsed);
        if (error != SHIMMY_REL_OK && !shimmy_release_is_checksums(names[i])) {
            (void)fprintf(stderr, "%s: %s\n", names[i], shimmy_release_error_text(error));
            return 1;
        }
    }
    return 0;
}

static int cmd_glob(int argc, char **argv)
{
    FileTraits t;
    ShimmyReleaseError error;
    if (!read_traits(argc, argv, &t)) {
        return usage();
    }
    size_t need = shimmy_release_glob(t.platform, t.arch, t.kind, t.ext, NULL, 0, &error);
    char *text = measured(need);
    if (!text) {
        (void)fprintf(stderr, "refused: %s\n", shimmy_release_error_text(error));
        return 1;
    }
    shimmy_release_glob(t.platform, t.arch, t.kind, t.ext, text, need + 1, &error);
    puts(text);
    free(text);
    return 0;
}

static const char *base_name(const char *path)
{
    const char *name = path;
    for (const char *p = path; *p; ++p) {
        if (*p == '/' || *p == '\\') {
            name = p + 1;
        }
    }
    return name;
}

static bool hash_file(const char *path, char hex[65])
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        return false;
    }
    ShimmySha256 ctx;
    unsigned char chunk[65536];
    size_t got;
    shimmy_sha256_init(&ctx);
    do {
        got = fread(chunk, 1, sizeof chunk, f);
        shimmy_sha256_update(&ctx, chunk, got);
    } while (got == sizeof chunk);
    bool ok = !ferror(f);
    ok = fclose(f) == 0 && ok;
    if (ok) {
        shimmy_sha256_hex(&ctx, hex);
    }
    return ok;
}

static char *read_text(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        return NULL;
    }
    size_t size = 0, cap = 4096;
    char *text = (char *)malloc(cap);
    while (text) {
        size += fread(text + size, 1, cap - size - 1, f);
        if (size + 1 < cap) {
            break;
        }
        cap *= 2;
        char *grown = (char *)realloc(text, cap);
        if (!grown) {
            free(text);
        }
        text = grown;
    }
    bool bad = ferror(f) != 0;
    bad = fclose(f) != 0 || bad;
    if (!text) {
        out_of_memory();
    }
    text[size] = '\0';
    /* Text after a zero byte would stay out of every check. */
    if (bad || strlen(text) != size) {
        free(text);
        return NULL;
    }
    return text;
}

/* Hashes each file into one row. The caller frees both lists, also after a failure. */
static bool hash_all(size_t count, char **paths, ShimmyScanFile **files_out, char **hashes_out)
{
    ShimmyScanFile *files = (ShimmyScanFile *)calloc(count, sizeof *files);
    char *hashes = (char *)calloc(count, 65u);
    if (!files || !hashes) {
        out_of_memory();
    }
    *files_out = files;
    *hashes_out = hashes;
    for (size_t i = 0; i < count; ++i) {
        char *hex = hashes + i * 65u;
        if (!hash_file(paths[i], hex)) {
            (void)fprintf(stderr, "cannot read %s\n", paths[i]);
            return false;
        }
        files[i].name = base_name(paths[i]);
        files[i].sha256 = hex;
    }
    return true;
}

static int cmd_sums(size_t count, char **paths)
{
    ShimmyScanFile *files = NULL;
    char *hashes = NULL;
    int status = 1;
    if (hash_all(count, paths, &files, &hashes)) {
        status = 0;
        for (size_t i = 0; i < count && status == 0; ++i) {
            size_t need = shimmy_release_checksum_line(files[i].sha256, files[i].name, NULL, 0);
            char *line = measured(need);
            if (!line) {
                (void)fprintf(stderr, "refused %s\n", files[i].name);
                status = 1;
                break;
            }
            shimmy_release_checksum_line(files[i].sha256, files[i].name, line, need + 1);
            (void)fputs(line, stdout);
            free(line);
        }
    }
    free(files);
    free(hashes);
    return status;
}

/* Reads the receipt and the files, and checks the receipt. kind is yarax or attestation. On success the files and
 * hashes are returned for the caller to free, on a refusal they are freed and false is returned. */
static bool verify_receipt(const char *kind, const char *receipt_path, size_t count, char **paths,
                           ShimmyScanFile **files_out, char **hashes_out)
{
    bool yarax = strcmp(kind, "yarax") == 0;
    if (!yarax && strcmp(kind, "attestation") != 0) {
        (void)fprintf(stderr, "receipt kind is yarax or attestation\n");
        return false;
    }
    char *receipt = read_text(receipt_path);
    ShimmyScanFile *files = NULL;
    char *hashes = NULL;
    bool ok = false;
    if (!receipt) {
        (void)fprintf(stderr, "cannot read %s as text\n", receipt_path);
    } else if (hash_all(count, paths, &files, &hashes)) {
        size_t bad = 0;
        bool name_it;
        if (yarax) {
            ShimmyYaraxError error = shimmy_yarax_verify(receipt, files, count, &bad);
            ok = error == SHIMMY_YARAX_OK;
            name_it = error == SHIMMY_YARAX_ERR_HASH || error == SHIMMY_YARAX_ERR_DIGEST ||
                      error == SHIMMY_YARAX_ERR_STATUS || error == SHIMMY_YARAX_ERR_MISSING;
            if (!ok) {
                (void)fprintf(stderr, "receipt refused: %s\n", shimmy_yarax_error_text(error));
            }
        } else {
            ShimmyAttestError error = shimmy_attestation_verify(receipt, files, count, &bad);
            ok = error == SHIMMY_ATTEST_OK;
            name_it = error == SHIMMY_ATTEST_ERR_HASH || error == SHIMMY_ATTEST_ERR_DIGEST ||
                      error == SHIMMY_ATTEST_ERR_STATUS || error == SHIMMY_ATTEST_ERR_MISSING;
            if (!ok) {
                (void)fprintf(stderr, "receipt refused: %s\n", shimmy_attestation_error_text(error));
            }
        }
        if (!ok && name_it) {
            (void)fprintf(stderr, "file: %s\n", files[bad].name);
        }
    }
    free(receipt);
    if (!ok) {
        free(files);
        free(hashes);
        return false;
    }
    *files_out = files;
    *hashes_out = hashes;
    return true;
}

static int cmd_verify(char **argv, size_t count)
{
    ShimmyScanFile *files = NULL;
    char *hashes = NULL;
    if (!verify_receipt(argv[0], argv[1], count, argv + 2, &files, &hashes)) {
        return 1;
    }
    free(files);
    free(hashes);
    return 0;
}

static int cmd_table(char **argv, size_t count)
{
    ShimmyScanFile *files = NULL;
    char *hashes = NULL;
    if (!verify_receipt(argv[0], argv[1], count, argv + 3, &files, &hashes)) {
        return 1;
    }
    int status = 1;
    ShimmyScanError error = SHIMMY_SCAN_OK;
    size_t bad = 0;
    size_t need = shimmy_scan_table(files, count, argv[2], NULL, 0, &error, &bad);
    char *text = measured(need);
    if (!text) {
        (void)fprintf(stderr, "table refused: %s\n", shimmy_scan_error_text(error));
    } else {
        shimmy_scan_table(files, count, argv[2], text, need + 1, &error, &bad);
        (void)fputs(text, stdout);
        free(text);
        status = 0;
    }
    free(files);
    free(hashes);
    return status;
}

/** The argument count of the standard command. */
enum { STANDARD_ARGC = 3 };

/** Prints one broken rule of the release standard. */
static void print_finding(const char *path, const char *rule, const char *message, void *userdata)
{
    (void)userdata;
    (void)printf("%s: %s: %s\n", path, rule, message);
}

/** Checks a project and returns 0 when clean, 1 with findings and 2 when it cannot be read. */
static int cmd_standard(const char *root)
{
    size_t findings = 0;
    if (!shimmy_standard_check(root, print_finding, NULL, &findings)) {
        (void)fprintf(stderr, "standard: cannot check %s\n", root);
        return 2;
    }
    (void)printf("release: %zu findings\n", findings);
    return findings ? 1 : 0;
}

/** Runs the two commands that read a receipt, and prints the usage for anything else. */
static int run_receipt_command(const char *command, int argc, char **argv)
{
    if (strcmp(command, "verify") == 0 && argc >= 5) {
        return cmd_verify(argv + 2, (size_t)argc - 4u);
    }
    if (strcmp(command, "table") == 0 && argc >= 6) {
        return cmd_table(argv + 2, (size_t)argc - 5u);
    }
    return usage();
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        return usage();
    }
    const char *command = argv[1];
    if (strcmp(command, "standard") == 0 && argc == STANDARD_ARGC) {
        return cmd_standard(argv[2]);
    }
    if (strcmp(command, "name") == 0 && (argc == 7 || argc == 8)) {
        return cmd_name(argc - 2, argv + 2);
    }
    if (strcmp(command, "check") == 0 && argc >= 3) {
        return cmd_check((size_t)argc - 2u, argv + 2);
    }
    if (strcmp(command, "glob") == 0 && (argc == 5 || argc == 6)) {
        return cmd_glob(argc - 2, argv + 2);
    }
    if (strcmp(command, "sums") == 0 && argc >= 3) {
        return cmd_sums((size_t)argc - 2u, argv + 2);
    }
    return run_receipt_command(command, argc, argv);
}
