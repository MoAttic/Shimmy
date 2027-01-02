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
 * KIND is installer or portable. EXT is exe, msi, zip, run, tar.gz, AppImage or apk. The scan table holds
 * file names as plain code, a Clean badge image with no link, and SHA-256 hashes. */

#include "shimmy/release.h"
#include "shimmy_standard.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/** Fixed sizes of the helper and the argument count of each command. */
enum {
    HASH_CHUNK_BYTES = 65536,
    TEXT_FIRST_BYTES = 4096,
    TRAITS_WITH_ARCH = 4,
    STANDARD_ARGC = 3,
    LIST_MIN_ARGC = 3,
    GLOB_ARGC = 5,
    NAME_ARGC = 7,
    VERIFY_MIN_ARGC = 5,
    VERIFY_LEAD_ARGC = 4,
    TABLE_MIN_ARGC = 6,
    TABLE_LEAD_ARGC = 5,
    TABLE_FILES_AT = 3 /* The files of a table command follow the kind, the receipt and the badge. */
};

/** Prints how to call the helper and returns the exit code of a bad call. */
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

/** Finds a word in a list and answers its place. */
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

/** Reads the platform word of the command line. */
static bool read_platform(const char *text, ShimmyReleasePlatform *out)
{
    static const char *const names[] = {"windows", "linux", "android"};
    int v;
    if (!pick(text, names, (int)(sizeof names / sizeof names[0]), &v)) {
        return false;
    }
    *out = (ShimmyReleasePlatform)v;
    return true;
}

/** One processor word of the command line. */
typedef struct {
    const char *word;
    ShimmyReleaseArch arch;
} ArchWord;

/** Reads the processor word of the command line. */
static bool read_arch(const char *text, ShimmyReleaseArch *out)
{
    static const ArchWord words[] = {
        {"x86_64", SHIMMY_REL_X86_64},       {"x64", SHIMMY_REL_X86_64},
        {"amd64", SHIMMY_REL_X86_64},        {"x86", SHIMMY_REL_X86},
        {"i386", SHIMMY_REL_X86},            {"i686", SHIMMY_REL_X86},
        {"win32", SHIMMY_REL_X86},           {"arm64", SHIMMY_REL_ARM64},
        {"aarch64", SHIMMY_REL_ARM64},       {"armv7", SHIMMY_REL_ARMV7},
        {"armhf", SHIMMY_REL_ARMV7},         {"arm", SHIMMY_REL_ARMV7},
        {"universal", SHIMMY_REL_UNIVERSAL}, {"Universal", SHIMMY_REL_UNIVERSAL},
    };
    for (size_t i = 0; i < sizeof words / sizeof words[0]; ++i) {
        if (strcmp(text, words[i].word) == 0) {
            *out = words[i].arch;
            return true;
        }
    }
    return false;
}

/** Reads the installer or portable word of the command line. */
static bool read_kind(const char *text, ShimmyReleaseKind *out)
{
    static const char *const names[] = {"installer", "portable"};
    int v;
    if (!pick(text, names, (int)(sizeof names / sizeof names[0]), &v)) {
        return false;
    }
    *out = (ShimmyReleaseKind)v;
    return true;
}

/** Reads the extension word of the command line. */
static bool read_ext(const char *text, ShimmyReleaseExt *out)
{
    static const char *const names[] = {"exe", "zip", "run", "tar.gz", "AppImage", "apk", "msi"};
    int v;
    if (!pick(text, names, (int)(sizeof names / sizeof names[0]), &v)) {
        return false;
    }
    *out = (ShimmyReleaseExt)v;
    return true;
}

/** Ends the helper when memory runs out. */
static _Noreturn void out_of_memory(void)
{
    (void)fputs("out of memory\n", stderr);
    exit(1);
}

/** Room for text from a writer that follows snprintf: measure, then write. NULL when the writer refused. */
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

/** PLATFORM [ARCH] KIND EXT, the words that name and glob share. */
typedef struct {
    ShimmyReleasePlatform platform;
    ShimmyReleaseArch arch;
    ShimmyReleaseKind kind;
    ShimmyReleaseExt ext;
} FileTraits;

/** Reads the file traits from the words of name and glob. */
static bool read_traits(int argc, char **argv, FileTraits *out)
{
    bool has_arch = argc == TRAITS_WITH_ARCH;
    char **tail = argv + (has_arch ? 2 : 1);
    out->arch = SHIMMY_REL_X86_64;
    if (!read_platform(argv[0], &out->platform)) {
        return false;
    }
    if (has_arch && !read_arch(argv[1], &out->arch)) {
        return false;
    }
    return read_kind(tail[0], &out->kind) && read_ext(tail[1], &out->ext);
}

/** Prints the canonical name of a release file. */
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

/** Validates release file names and stops at the first refusal. */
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

/** Prints the launcher glob of one kind of file. */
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

/** Returns the part of a path after its last separator. */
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

/** Writes the SHA-256 of a file as hex digits. */
static bool hash_file(const char *path, char hex[SHIMMY_SHA256_HEX_SIZE])
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        return false;
    }
    ShimmySha256 ctx;
    unsigned char chunk[HASH_CHUNK_BYTES];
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

/** Reads a text file whole, refusing one that holds a zero byte. */
static char *read_text(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        return NULL;
    }
    size_t size = 0, cap = TEXT_FIRST_BYTES;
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

/** Hashes each file into one row. The caller frees both lists, also after a failure. */
static bool hash_all(size_t count, char **paths, ShimmyScanFile **files_out, char **hashes_out)
{
    ShimmyScanFile *files = (ShimmyScanFile *)calloc(count, sizeof *files);
    char *hashes = (char *)calloc(count, SHIMMY_SHA256_HEX_SIZE);
    if (!files || !hashes) {
        out_of_memory();
    }
    *files_out = files;
    *hashes_out = hashes;
    for (size_t i = 0; i < count; ++i) {
        char *hex = hashes + i * SHIMMY_SHA256_HEX_SIZE;
        if (!hash_file(paths[i], hex)) {
            (void)fprintf(stderr, "cannot read %s\n", paths[i]);
            return false;
        }
        files[i].name = base_name(paths[i]);
        files[i].sha256 = hex;
    }
    return true;
}

/** Prints a checksum line for each file. */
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

/** The receipt and the files that a verify or table command names. */
typedef struct {
    const char *kind;
    const char *receipt_path;
    size_t count;
    char **paths;
} ReceiptRequest;

/** The hashed files that a verified receipt covers, which the caller frees. */
typedef struct {
    ShimmyScanFile *files;
    char *hashes;
} ScanRows;

/** Frees both lists of a set of rows. */
static void free_rows(ScanRows *rows)
{
    free(rows->files);
    free(rows->hashes);
}

/** Checks a YARA-X receipt over the files and prints why it is refused. */
static bool yarax_covers(const char *receipt, const ShimmyScanFile *files, size_t count)
{
    size_t bad = 0;
    ShimmyYaraxError error = shimmy_yarax_verify(receipt, files, count, &bad);
    if (error == SHIMMY_YARAX_OK) {
        return true;
    }
    (void)fprintf(stderr, "receipt refused: %s\n", shimmy_yarax_error_text(error));
    bool content = error == SHIMMY_YARAX_ERR_HASH || error == SHIMMY_YARAX_ERR_DIGEST;
    bool absent = error == SHIMMY_YARAX_ERR_STATUS || error == SHIMMY_YARAX_ERR_MISSING;
    if (content || absent) {
        (void)fprintf(stderr, "file: %s\n", files[bad].name);
    }
    return false;
}

/** Checks an attestation receipt over the files and prints why it is refused. */
static bool attestation_covers(const char *receipt, const ShimmyScanFile *files, size_t count)
{
    size_t bad = 0;
    ShimmyAttestError error = shimmy_attestation_verify(receipt, files, count, &bad);
    if (error == SHIMMY_ATTEST_OK) {
        return true;
    }
    (void)fprintf(stderr, "receipt refused: %s\n", shimmy_attestation_error_text(error));
    bool content = error == SHIMMY_ATTEST_ERR_HASH || error == SHIMMY_ATTEST_ERR_DIGEST;
    bool absent = error == SHIMMY_ATTEST_ERR_STATUS || error == SHIMMY_ATTEST_ERR_MISSING;
    if (content || absent) {
        (void)fprintf(stderr, "file: %s\n", files[bad].name);
    }
    return false;
}

/** Reads the receipt and the files and checks the receipt. On success rows holds the files for the
 * caller to free, on a refusal it stays empty. */
static bool verify_receipt(const ReceiptRequest *request, ScanRows *rows)
{
    bool yarax = strcmp(request->kind, "yarax") == 0;
    if (!yarax && strcmp(request->kind, "attestation") != 0) {
        (void)fprintf(stderr, "receipt kind is yarax or attestation\n");
        return false;
    }
    char *receipt = read_text(request->receipt_path);
    ScanRows found = {0};
    bool ok = false;
    if (!receipt) {
        (void)fprintf(stderr, "cannot read %s as text\n", request->receipt_path);
    } else if (hash_all(request->count, request->paths, &found.files, &found.hashes)) {
        ok = yarax ? yarax_covers(receipt, found.files, request->count)
                   : attestation_covers(receipt, found.files, request->count);
    }
    free(receipt);
    if (!ok) {
        free_rows(&found);
        return false;
    }
    *rows = found;
    return true;
}

/** Verifies a receipt over the named files. */
static int cmd_verify(char **argv, size_t count)
{
    ReceiptRequest request = {argv[0], argv[1], count, argv + 2};
    ScanRows rows = {0};
    if (!verify_receipt(&request, &rows)) {
        return 1;
    }
    free_rows(&rows);
    return 0;
}

/** Verifies a receipt and prints the virus scan table of the files. */
static int cmd_table(char **argv, size_t count)
{
    ReceiptRequest request = {argv[0], argv[1], count, argv + TABLE_FILES_AT};
    ScanRows rows = {0};
    if (!verify_receipt(&request, &rows)) {
        return 1;
    }
    int status = 1;
    ShimmyScanError error = SHIMMY_SCAN_OK;
    size_t bad = 0;
    size_t need = shimmy_scan_table(rows.files, count, argv[2], NULL, 0, &error, &bad);
    char *text = measured(need);
    if (!text) {
        (void)fprintf(stderr, "table refused: %s\n", shimmy_scan_error_text(error));
    } else {
        shimmy_scan_table(rows.files, count, argv[2], text, need + 1, &error, &bad);
        (void)fputs(text, stdout);
        free(text);
        status = 0;
    }
    free_rows(&rows);
    return status;
}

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
    if (strcmp(command, "verify") == 0 && argc >= VERIFY_MIN_ARGC) {
        return cmd_verify(argv + 2, (size_t)(argc - VERIFY_LEAD_ARGC));
    }
    if (strcmp(command, "table") == 0 && argc >= TABLE_MIN_ARGC) {
        return cmd_table(argv + 2, (size_t)(argc - TABLE_LEAD_ARGC));
    }
    return usage();
}

/** Picks the command from the first argument. */
int main(int argc, char **argv)
{
    if (argc < 2) {
        return usage();
    }
    const char *command = argv[1];
    /* name and glob take one argument more when they spell the processor. */
    bool name_argc = argc == NAME_ARGC || argc == NAME_ARGC + 1;
    bool glob_argc = argc == GLOB_ARGC || argc == GLOB_ARGC + 1;
    if (strcmp(command, "standard") == 0 && argc == STANDARD_ARGC) {
        return cmd_standard(argv[2]);
    }
    if (strcmp(command, "name") == 0 && name_argc) {
        return cmd_name(argc - 2, argv + 2);
    }
    if (strcmp(command, "check") == 0 && argc >= LIST_MIN_ARGC) {
        return cmd_check((size_t)(argc - 2), argv + 2);
    }
    if (strcmp(command, "glob") == 0 && glob_argc) {
        return cmd_glob(argc - 2, argv + 2);
    }
    if (strcmp(command, "sums") == 0 && argc >= LIST_MIN_ARGC) {
        return cmd_sums((size_t)(argc - 2), argv + 2);
    }
    return run_receipt_command(command, argc, argv);
}
