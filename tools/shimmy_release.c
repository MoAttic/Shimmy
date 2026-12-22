/* SPDX-License-Identifier: MIT */
/* The release helper for build scripts.
 *
 *   shimmy_release name PRODUCT VERSION PLATFORM [ARCH] KIND EXT  print the canonical file name
 *   shimmy_release check NAME...                                  validate file names, exit 1 on the first refusal
 *   shimmy_release glob PLATFORM [ARCH] KIND EXT                  print the launcher glob for one kind of file
 *   shimmy_release sums FILE...                                   print SHA256SUMS lines
 *   shimmy_release verify KIND RECEIPT FILE...                    verify a receipt, exit 1 on a refusal
 *   shimmy_release table KIND RECEIPT BADGE_URL FILE...           verify a receipt, print the scan table
 *
 * KIND is yarax for a YARA-X scan receipt or attestation for a GitHub Artifact Attestations receipt.
 * PLATFORM is windows, linux or android. ARCH is x86_64 (default), x86, arm64, armv7 or universal.
 * KIND is installer or portable. EXT is exe, zip, run, tar.gz, AppImage or apk. The scan table holds
 * file names as plain code, a Clean badge image with no link, and SHA-256 hashes. */

#include "shimmy/release.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int usage(void)
{
    fputs("usage: shimmy_release name PRODUCT VERSION PLATFORM [ARCH] KIND EXT\n"
          "       shimmy_release check NAME...\n"
          "       shimmy_release glob PLATFORM [ARCH] KIND EXT\n"
          "       shimmy_release sums FILE...\n"
          "       shimmy_release verify KIND RECEIPT FILE...\n"
          "       shimmy_release table KIND RECEIPT BADGE_URL FILE...\n",
          stderr);
    return 2;
}

static bool pick(const char *text, const char *const *names, int count, int *value)
{
    for (int i = 0; i < count; ++i)
        if (strcmp(text, names[i]) == 0) {
            *value = i;
            return true;
        }
    return false;
}

static bool read_platform(const char *text, ShimmyReleasePlatform *out)
{
    static const char *const names[] = {"windows", "linux", "android"};
    int v;
    if (!pick(text, names, 3, &v))
        return false;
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
    if (!pick(text, names, 2, &v))
        return false;
    *out = (ShimmyReleaseKind)v;
    return true;
}

static bool read_ext(const char *text, ShimmyReleaseExt *out)
{
    static const char *const names[] = {"exe", "zip", "run", "tar.gz", "AppImage", "apk"};
    int v;
    if (!pick(text, names, 6, &v))
        return false;
    *out = (ShimmyReleaseExt)v;
    return true;
}

/* Prints text from a writer that follows snprintf: measure, then write. */
static char *measured(size_t need)
{
    return need ? (char *)malloc(need + 1) : NULL;
}

static int cmd_name(int argc, char **argv)
{
    ShimmyReleasePlatform platform;
    ShimmyReleaseArch arch = SHIMMY_REL_X86_64;
    ShimmyReleaseKind kind;
    ShimmyReleaseExt ext;
    ShimmyReleaseError error;
    int offset = 3;
    if (!read_platform(argv[2], &platform))
        return usage();
    if (argc == 6) {
        if (!read_arch(argv[3], &arch))
            return usage();
        offset = 4;
    }
    if (!read_kind(argv[offset], &kind) || !read_ext(argv[offset + 1], &ext))
        return usage();
    size_t need = shimmy_release_make(argv[0], argv[1], platform, arch, kind, ext, NULL, 0, &error);
    char *text = measured(need);
    if (!text) {
        fprintf(stderr, "refused: %s\n", shimmy_release_error_text(error));
        return 1;
    }
    shimmy_release_make(argv[0], argv[1], platform, arch, kind, ext, text, need + 1, &error);
    puts(text);
    free(text);
    return 0;
}

static int cmd_check(int count, char **names)
{
    for (int i = 0; i < count; ++i) {
        ShimmyReleaseName parsed;
        ShimmyReleaseError error = shimmy_release_parse(names[i], &parsed);
        if (error != SHIMMY_REL_OK && !shimmy_release_is_checksums(names[i])) {
            fprintf(stderr, "%s: %s\n", names[i], shimmy_release_error_text(error));
            return 1;
        }
    }
    return 0;
}

static int cmd_glob(int argc, char **argv)
{
    ShimmyReleasePlatform platform;
    ShimmyReleaseArch arch = SHIMMY_REL_X86_64;
    ShimmyReleaseKind kind;
    ShimmyReleaseExt ext;
    ShimmyReleaseError error;
    int offset = 1;
    if (!read_platform(argv[0], &platform))
        return usage();
    if (argc == 4) {
        if (!read_arch(argv[1], &arch))
            return usage();
        offset = 2;
    }
    if (!read_kind(argv[offset], &kind) || !read_ext(argv[offset + 1], &ext))
        return usage();
    size_t need = shimmy_release_glob(platform, arch, kind, ext, NULL, 0, &error);
    char *text = measured(need);
    if (!text) {
        fprintf(stderr, "refused: %s\n", shimmy_release_error_text(error));
        return 1;
    }
    shimmy_release_glob(platform, arch, kind, ext, text, need + 1, &error);
    puts(text);
    free(text);
    return 0;
}

static const char *base_name(const char *path)
{
    const char *name = path;
    for (const char *p = path; *p; ++p)
        if (*p == '/' || *p == '\\')
            name = p + 1;
    return name;
}

static bool hash_file(const char *path, char hex[65])
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return false;
    ShimmySha256 ctx;
    unsigned char chunk[65536];
    size_t got;
    shimmy_sha256_init(&ctx);
    while ((got = fread(chunk, 1, sizeof chunk, f)) > 0)
        shimmy_sha256_update(&ctx, chunk, got);
    bool ok = !ferror(f);
    fclose(f);
    if (ok)
        shimmy_sha256_hex(&ctx, hex);
    return ok;
}

static char *read_text(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    size_t size = 0, cap = 4096;
    char *text = (char *)malloc(cap);
    while (text) {
        size_t got = fread(text + size, 1, cap - size - 1, f);
        size += got;
        if (got == 0)
            break;
        if (size + 1 >= cap) {
            cap *= 2;
            char *grown = (char *)realloc(text, cap);
            if (!grown) {
                free(text);
                text = NULL;
                break;
            }
            text = grown;
        }
    }
    bool bad = ferror(f) != 0;
    fclose(f);
    if (text && bad) {
        free(text);
        return NULL;
    }
    if (text)
        text[size] = '\0';
    return text;
}

/* Hashes each file into one row. hashes holds count strings of 65 bytes. */
static bool hash_all(int count, char **paths, ShimmyScanFile *files, char *hashes)
{
    for (int i = 0; i < count; ++i) {
        char *hex = hashes + (size_t)i * 65u;
        if (!hash_file(paths[i], hex)) {
            fprintf(stderr, "cannot read %s\n", paths[i]);
            return false;
        }
        files[i].name = base_name(paths[i]);
        files[i].sha256 = hex;
    }
    return true;
}

static int cmd_sums(int count, char **paths)
{
    ShimmyScanFile *files = (ShimmyScanFile *)calloc((size_t)count, sizeof *files);
    char *hashes = (char *)calloc((size_t)count, 65u);
    int status = 1;
    if (files && hashes && hash_all(count, paths, files, hashes)) {
        status = 0;
        for (int i = 0; i < count && status == 0; ++i) {
            size_t need = shimmy_release_checksum_line(files[i].sha256, files[i].name, NULL, 0);
            char *line = measured(need);
            if (!line) {
                fprintf(stderr, "refused %s\n", files[i].name);
                status = 1;
                break;
            }
            shimmy_release_checksum_line(files[i].sha256, files[i].name, line, need + 1);
            fputs(line, stdout);
            free(line);
        }
    }
    free(files);
    free(hashes);
    return status;
}

/* Reads the receipt and the files, and checks the receipt. kind is yarax or attestation. On success the files and
 * hashes are returned for the caller to free, on a refusal they are freed and false is returned. */
static bool verify_receipt(const char *kind, const char *receipt_path, int count, char **paths,
                           ShimmyScanFile **files_out, char **hashes_out)
{
    bool yarax = strcmp(kind, "yarax") == 0;
    if (!yarax && strcmp(kind, "attestation") != 0) {
        fprintf(stderr, "receipt kind is yarax or attestation\n");
        return false;
    }
    char *receipt = read_text(receipt_path);
    ShimmyScanFile *files = (ShimmyScanFile *)calloc((size_t)count, sizeof *files);
    char *hashes = (char *)calloc((size_t)count, 65u);
    bool ok = false;
    if (!receipt) {
        fprintf(stderr, "cannot read %s\n", receipt_path);
    } else if (files && hashes && hash_all(count, paths, files, hashes)) {
        size_t bad = 0;
        bool name_it;
        if (yarax) {
            ShimmyYaraxError error = shimmy_yarax_verify(receipt, files, (size_t)count, &bad);
            ok = error == SHIMMY_YARAX_OK;
            name_it = error == SHIMMY_YARAX_ERR_HASH || error == SHIMMY_YARAX_ERR_DIGEST ||
                      error == SHIMMY_YARAX_ERR_STATUS || error == SHIMMY_YARAX_ERR_MISSING;
            if (!ok)
                fprintf(stderr, "receipt refused: %s\n", shimmy_yarax_error_text(error));
        } else {
            ShimmyAttestError error = shimmy_attestation_verify(receipt, files, (size_t)count, &bad);
            ok = error == SHIMMY_ATTEST_OK;
            name_it = error == SHIMMY_ATTEST_ERR_HASH || error == SHIMMY_ATTEST_ERR_DIGEST ||
                      error == SHIMMY_ATTEST_ERR_STATUS || error == SHIMMY_ATTEST_ERR_MISSING;
            if (!ok)
                fprintf(stderr, "receipt refused: %s\n", shimmy_attestation_error_text(error));
        }
        if (!ok && name_it)
            fprintf(stderr, "file: %s\n", files[bad].name);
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

static int cmd_verify(char **argv, int count)
{
    ShimmyScanFile *files = NULL;
    char *hashes = NULL;
    if (!verify_receipt(argv[0], argv[1], count, argv + 2, &files, &hashes))
        return 1;
    free(files);
    free(hashes);
    return 0;
}

static int cmd_table(char **argv, int count)
{
    ShimmyScanFile *files = NULL;
    char *hashes = NULL;
    if (!verify_receipt(argv[0], argv[1], count, argv + 3, &files, &hashes))
        return 1;
    int status = 1;
    ShimmyScanError error = SHIMMY_SCAN_OK;
    size_t bad = 0;
    size_t need = shimmy_scan_table(files, (size_t)count, argv[2], NULL, 0, &error, &bad);
    char *text = measured(need);
    if (!text) {
        fprintf(stderr, "table refused: %s\n", shimmy_scan_error_text(error));
    } else {
        shimmy_scan_table(files, (size_t)count, argv[2], text, need + 1, &error, &bad);
        fputs(text, stdout);
        free(text);
        status = 0;
    }
    free(files);
    free(hashes);
    return status;
}

int main(int argc, char **argv)
{
    if (argc < 2)
        return usage();
    const char *command = argv[1];
    if (strcmp(command, "name") == 0 && (argc == 7 || argc == 8))
        return cmd_name(argc - 2, argv + 2);
    if (strcmp(command, "check") == 0 && argc >= 3)
        return cmd_check(argc - 2, argv + 2);
    if (strcmp(command, "glob") == 0 && (argc == 5 || argc == 6))
        return cmd_glob(argc - 2, argv + 2);
    if (strcmp(command, "sums") == 0 && argc >= 3)
        return cmd_sums(argc - 2, argv + 2);
    if (strcmp(command, "verify") == 0 && argc >= 5)
        return cmd_verify(argv + 2, argc - 4);
    if (strcmp(command, "table") == 0 && argc >= 6)
        return cmd_table(argv + 2, argc - 5);
    return usage();
}
