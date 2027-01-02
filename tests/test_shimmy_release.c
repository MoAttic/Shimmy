/* SPDX-License-Identifier: MIT */
/* Release naming, launcher globs, SHA-256, YARA-X and attestation receipts and the virus scan table. */
#include "shimmy/release.h"
#include "must_format.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_checks;

static void check(bool cond, const char *msg)
{
    ++g_checks;
    if (!cond) {
        (void)fprintf(stderr, "FAIL: %s\n", msg);
        exit(1);
    }
}

static bool same(const char *a, const char *b)
{
    return strcmp(a, b) == 0;
}

typedef struct {
    ShimmyReleasePlatform platform;
    ShimmyReleaseKind kind;
    ShimmyReleaseExt ext;
    const char *suffix;
} Combo;

static const Combo k_combos[] = {
    {SHIMMY_REL_WINDOWS, SHIMMY_REL_INSTALLER, SHIMMY_REL_EXE, "Windows-x86_64-Installer.exe"},
    {SHIMMY_REL_WINDOWS, SHIMMY_REL_PORTABLE, SHIMMY_REL_ZIP, "Windows-x86_64-Portable.zip"},
    {SHIMMY_REL_LINUX, SHIMMY_REL_INSTALLER, SHIMMY_REL_RUN, "Linux-x86_64-Installer.run"},
    {SHIMMY_REL_LINUX, SHIMMY_REL_PORTABLE, SHIMMY_REL_TAR_GZ, "Linux-x86_64-Portable.tar.gz"},
    {SHIMMY_REL_LINUX, SHIMMY_REL_PORTABLE, SHIMMY_REL_APPIMAGE, "Linux-x86_64-Portable.AppImage"},
    {SHIMMY_REL_ANDROID, SHIMMY_REL_INSTALLER, SHIMMY_REL_APK, "Android-Universal-Installer.apk"},
    {SHIMMY_REL_WINDOWS, SHIMMY_REL_INSTALLER, SHIMMY_REL_MSI, "Windows-x86_64-Installer.msi"},
};
#define COMBO_COUNT (sizeof k_combos / sizeof k_combos[0])

/* Writes a name with the measure then write pattern, into a heap string of exactly the needed size. */
static char *make(const char *product, const char *version, const Combo *c)
{
    ShimmyReleaseError error;
    size_t need = shimmy_release_make(product, version, c->platform, SHIMMY_REL_X86_64, c->kind, c->ext, NULL, 0,
                                      &error);
    check(need > 0, "name measures");
    char *text = (char *)malloc(need + 1);
    check(text != NULL, "allocation");
    check(shimmy_release_make(product, version, c->platform, SHIMMY_REL_X86_64, c->kind, c->ext, text, need + 1,
                              &error) == need,
          "name writes what it measured");
    return text;
}

static void names(void)
{
    for (size_t i = 0; i < COMBO_COUNT; ++i) {
        char expect[128];
        must_format(expect, sizeof expect, "Game-1.2.3-%s", k_combos[i].suffix);
        char *got = make("Game", "1.2.3", &k_combos[i]);
        check(same(got, expect), expect);
        free(got);
    }

    /* Truncation never overruns and still reports the full length. */
    char tiny[8];
    memset(tiny, 'x', sizeof tiny);
    size_t need = shimmy_release_make("Game", "1.2.3", SHIMMY_REL_WINDOWS, SHIMMY_REL_X86_64, SHIMMY_REL_INSTALLER,
                                      SHIMMY_REL_EXE, tiny, 5, NULL);
    check(need == strlen("Game-1.2.3-Windows-x86_64-Installer.exe"), "truncated write reports full length");
    check(same(tiny, "Game") && tiny[5] == 'x', "truncated write ends in NUL inside the cap");

    /* A long product has no limit. */
    char long_product[4001];
    memset(long_product, 'p', sizeof long_product - 1);
    long_product[sizeof long_product - 1] = '\0';
    char *long_name = make(long_product, "1.0", &k_combos[0]);
    check(strlen(long_name) == 4000 + strlen("-1.0-Windows-x86_64-Installer.exe"), "long product kept whole");
    ShimmyReleaseName parsed;
    check(shimmy_release_parse(long_name, &parsed) == SHIMMY_REL_OK && parsed.product_len == 4000, "long product parses");
    free(long_name);

    ShimmyReleaseError error;
    check(shimmy_release_make(NULL, "1", SHIMMY_REL_WINDOWS, SHIMMY_REL_X86_64, SHIMMY_REL_INSTALLER,
                              SHIMMY_REL_EXE, NULL, 0, &error) == 0 && error == SHIMMY_REL_ERR_PRODUCT,
          "no product");
    check(shimmy_release_make("Game", "v1", SHIMMY_REL_WINDOWS, SHIMMY_REL_X86_64, SHIMMY_REL_INSTALLER,
                              SHIMMY_REL_EXE, NULL, 0, &error) == 0 && error == SHIMMY_REL_ERR_VERSION,
          "version must start with a digit");
    check(shimmy_release_make("Game-2", "1", SHIMMY_REL_WINDOWS, SHIMMY_REL_X86_64, SHIMMY_REL_INSTALLER,
                              SHIMMY_REL_EXE, NULL, 0, &error) == 0 && error == SHIMMY_REL_ERR_PRODUCT,
          "a hyphen then a digit would hide the version");
    check(shimmy_release_make("Game One", "1", SHIMMY_REL_WINDOWS, SHIMMY_REL_X86_64, SHIMMY_REL_INSTALLER,
                              SHIMMY_REL_EXE, NULL, 0, &error) == 0 && error == SHIMMY_REL_ERR_PRODUCT,
          "no space in a product");
    check(shimmy_release_make("Game", "1", SHIMMY_REL_WINDOWS, SHIMMY_REL_X86_64, SHIMMY_REL_PORTABLE,
                              SHIMMY_REL_EXE, NULL, 0, &error) == 0 && error == SHIMMY_REL_ERR_EXT,
          "portable exe is not a release");
    check(shimmy_release_make("Game", "1", SHIMMY_REL_LINUX, SHIMMY_REL_X86_64, SHIMMY_REL_INSTALLER,
                              SHIMMY_REL_APPIMAGE, NULL, 0, &error) == 0 && error == SHIMMY_REL_ERR_EXT,
          "installer AppImage is not a release");
    check(shimmy_release_make("Game", "1", SHIMMY_REL_WINDOWS, SHIMMY_REL_UNIVERSAL, SHIMMY_REL_INSTALLER,
                              SHIMMY_REL_EXE, NULL, 0, &error) == 0 && error == SHIMMY_REL_ERR_ARCH,
          "desktop is never universal");
    check(shimmy_release_product_ok("Mighty-Game_2.x") && !shimmy_release_product_ok("") &&
              !shimmy_release_product_ok("-Game") && !shimmy_release_product_ok("Game-"),
          "product rules");
    check(shimmy_release_version_ok("1.0.0-beta.1+452") && !shimmy_release_version_ok("") &&
              !shimmy_release_version_ok("1 0"),
          "version rules");

    char *hyphen = make("Mighty-Game", "0.1.0-beta.2", &k_combos[1]);
    check(same(hyphen, "Mighty-Game-0.1.0-beta.2-Windows-x86_64-Portable.zip"), "hyphens in product and version");
    check(shimmy_release_parse(hyphen, &parsed) == SHIMMY_REL_OK, "hyphen name parses");
    check(parsed.product_len == 11 && memcmp(parsed.product, "Mighty-Game", 11) == 0, "hyphen product split");
    check(parsed.version_len == 12 && memcmp(parsed.version, "0.1.0-beta.2", 12) == 0, "hyphen version split");
    free(hyphen);
}

static void parsing(void)
{
    ShimmyReleaseName n;
    for (size_t i = 0; i < COMBO_COUNT; ++i) {
        char *name = make("Game", "1.2.3", &k_combos[i]);
        check(shimmy_release_parse(name, &n) == SHIMMY_REL_OK, name);
        check(n.platform == k_combos[i].platform && n.kind == k_combos[i].kind && n.ext == k_combos[i].ext, name);
        check(n.arch == (k_combos[i].platform == SHIMMY_REL_ANDROID ? SHIMMY_REL_UNIVERSAL : SHIMMY_REL_X86_64),
              "arch of a parsed name");
        check(n.product_len == 4 && n.version_len == 5 && memcmp(n.version, "1.2.3", 5) == 0, "parts of a name");
        /* Writing the parsed name again gives the same file name. */
        size_t need = shimmy_release_name(&n, NULL, 0, NULL);
        char *again = (char *)malloc(need + 1);
        check(again && shimmy_release_name(&n, again, need + 1, NULL) == need && same(again, name),
              "parse then write round trip");
        free(again);
        free(name);
    }

    /* x64 reads as x86_64, letter case does not matter, and the short Android form is taken. */
    check(shimmy_release_parse("Game-1.0-Windows-x64-Installer.exe", &n) == SHIMMY_REL_OK &&
              n.arch == SHIMMY_REL_X86_64,
          "x64 accepted");
    check(shimmy_release_parse("Game-1.0-windows-X64-portable.ZIP", &n) == SHIMMY_REL_OK &&
              n.kind == SHIMMY_REL_PORTABLE && n.ext == SHIMMY_REL_ZIP,
          "case does not matter");
    check(shimmy_release_parse("Game-1.0-Linux-x86_64-Portable.appimage", &n) == SHIMMY_REL_OK &&
              n.ext == SHIMMY_REL_APPIMAGE,
          "AppImage in any case");
    check(shimmy_release_parse("Game-1.0-Android-universal.apk", &n) == SHIMMY_REL_OK &&
              n.platform == SHIMMY_REL_ANDROID && n.kind == SHIMMY_REL_INSTALLER && n.arch == SHIMMY_REL_UNIVERSAL,
          "android universal apk accepted");
    check(shimmy_release_parse("Game-1.0-Android-Universal-Installer.apk", &n) == SHIMMY_REL_OK, "canonical android");

    /* Desktop names without a moniker are refused, for every desktop extension. */
    const char *missing[] = {"Game-1.0-Windows-x86_64.exe", "Game-1.0-Windows-x64.zip", "Game-1.0-Linux-x86_64.run",
                             "Game-1.0-Linux-x86_64.tar.gz", "Game-1.0-Linux-x64.AppImage",
                             "Game-1.0-Android-x86_64.apk"};
    for (size_t i = 0; i < sizeof missing / sizeof missing[0]; ++i) {
        check(shimmy_release_parse(missing[i], &n) == SHIMMY_REL_ERR_MISSING_KIND, missing[i]);
    }
    check(shimmy_release_parse("Game-1.0-Windows-universal.exe", &n) == SHIMMY_REL_ERR_MISSING_KIND,
          "universal alone is Android only");

    check(shimmy_release_parse("Game-1.0-Windows-x86_64-Setup.exe", &n) == SHIMMY_REL_ERR_KIND, "unknown kind");
    check(shimmy_release_parse("Game-1.0-Windows-x86_64-Installer.zip", &n) == SHIMMY_REL_ERR_EXT, "installer zip");
    check(shimmy_release_parse("Game-1.0-Windows-x86_64-Portable.exe", &n) == SHIMMY_REL_ERR_EXT, "portable exe");
    check(shimmy_release_parse("Game-1.0-Windows-x86_64-Portable.msi", &n) == SHIMMY_REL_ERR_EXT, "portable msi");
    check(shimmy_release_parse("Game-1.0-Linux-x86_64-Installer.AppImage", &n) == SHIMMY_REL_ERR_EXT,
          "installer AppImage");
    check(shimmy_release_parse("Game-1.0-Android-Universal-Portable.apk", &n) == SHIMMY_REL_ERR_EXT,
          "portable apk");
    check(shimmy_release_parse("Game-1.0-Windows-mips64-Installer.exe", &n) == SHIMMY_REL_ERR_ARCH, "unknown arch");
    check(shimmy_release_parse("Game-1.0-Windows-x86-Installer.exe", &n) == SHIMMY_REL_OK &&
              n.arch == SHIMMY_REL_X86,
          "windows x86 accepted");
    check(shimmy_release_parse("Game-1.0-Windows-i686-Portable.zip", &n) == SHIMMY_REL_OK &&
              n.arch == SHIMMY_REL_X86,
          "windows i686 maps to x86");
    check(shimmy_release_parse("Game-1.0-Linux-i386-Installer.run", &n) == SHIMMY_REL_OK &&
              n.arch == SHIMMY_REL_X86,
          "linux i386 maps to x86");
    check(shimmy_release_parse("Game-1.0-Linux-arm64-Portable.tar.gz", &n) == SHIMMY_REL_OK &&
              n.arch == SHIMMY_REL_ARM64,
          "linux arm64 accepted");
    check(shimmy_release_parse("Game-1.0-Linux-aarch64-Portable.tar.gz", &n) == SHIMMY_REL_OK &&
              n.arch == SHIMMY_REL_ARM64,
          "linux aarch64 maps to arm64");
    check(shimmy_release_parse("Game-1.0-Linux-armv7-Portable.tar.gz", &n) == SHIMMY_REL_OK &&
              n.arch == SHIMMY_REL_ARMV7,
          "linux armv7 accepted");
    check(shimmy_release_parse("Game-1.0-Linux-armhf-Installer.run", &n) == SHIMMY_REL_OK &&
              n.arch == SHIMMY_REL_ARMV7,
          "linux armhf maps to armv7");
    char x86_name[128];
    check(shimmy_release_make("Game", "1.2.3", SHIMMY_REL_WINDOWS, SHIMMY_REL_X86, SHIMMY_REL_INSTALLER,
                              SHIMMY_REL_EXE, x86_name, sizeof x86_name, NULL) > 0 &&
              same(x86_name, "Game-1.2.3-Windows-x86-Installer.exe"),
          "make x86 windows installer");
    char arm64_glob[128];
    check(shimmy_release_glob(SHIMMY_REL_LINUX, SHIMMY_REL_ARM64, SHIMMY_REL_PORTABLE, SHIMMY_REL_TAR_GZ, arm64_glob,
                              sizeof arm64_glob, NULL) > 0 &&
              same(arm64_glob, "*-Linux-arm64-Portable.tar.gz"),
          "glob linux arm64 portable");
    check(shimmy_release_parse("Game-1.0-Windows-Universal-Installer.exe", &n) == SHIMMY_REL_ERR_ARCH,
          "desktop universal");
    check(shimmy_release_parse("Game-1.0-Android-x86_64-Installer.apk", &n) == SHIMMY_REL_ERR_ARCH,
          "android must be universal");
    check(shimmy_release_parse("Game-1.0-Plan9-x86_64-Installer.exe", &n) == SHIMMY_REL_ERR_PLATFORM,
          "unknown platform");
    check(shimmy_release_parse("Game-Windows-x86_64-Installer.exe", &n) == SHIMMY_REL_ERR_VERSION, "no version");
    check(shimmy_release_parse("-1.0-Windows-x86_64-Installer.exe", &n) == SHIMMY_REL_ERR_PRODUCT, "no product");
    check(shimmy_release_parse("Installer.exe", &n) == SHIMMY_REL_ERR_FORMAT, "no hyphen");
    check(shimmy_release_parse("Game-1.0-Windows-x86_64-Installer", &n) == SHIMMY_REL_ERR_FORMAT, "no extension");
    check(shimmy_release_parse("dir/Game-1.0-Windows-x86_64-Installer.exe", &n) == SHIMMY_REL_ERR_FORMAT,
          "no directory part");
    check(shimmy_release_parse("", &n) == SHIMMY_REL_ERR_ARGUMENT && shimmy_release_parse(NULL, &n) ==
              SHIMMY_REL_ERR_ARGUMENT,
          "empty name");
    check(shimmy_release_parse("SHA256SUMS", &n) != SHIMMY_REL_OK, "the checksum list is not a release file");
    check(same(shimmy_release_checksums_name(), "SHA256SUMS") && shimmy_release_is_checksums("SHA256SUMS") &&
              !shimmy_release_is_checksums("sha256sums") && !shimmy_release_is_checksums(NULL),
          "checksum list name");
    check(shimmy_release_error_text(SHIMMY_REL_ERR_MISSING_KIND)[0] != '\0', "error text");
}

static void globs(void)
{
    /* The glob of each combination, then every pairing of globs and names across products and versions. */
    const char *products[] = {"Game", "Mighty-Game", "Game.Two"};
    const char *versions[] = {"1.0.0", "0.1.0-beta.2", "2.5.1+17"};
    for (size_t g = 0; g < COMBO_COUNT; ++g) {
        ShimmyReleaseError error;
        char glob[128];
        size_t len = shimmy_release_glob(k_combos[g].platform, SHIMMY_REL_X86_64, k_combos[g].kind, k_combos[g].ext,
                                         glob, sizeof glob, &error);
        check(len > 0 && len == strlen(glob), "glob written");
        char expect[128];
        must_format(expect, sizeof expect, "*-%s", k_combos[g].suffix);
        check(same(glob, expect), expect);
        check(glob[0] == '*' && strstr(glob, k_combos[g].kind == SHIMMY_REL_PORTABLE ? "Portable" : "Installer"),
              "a glob ends in its moniker");
        for (size_t n = 0; n < COMBO_COUNT; ++n) {
            for (size_t p = 0; p < 3; ++p) {
                for (size_t v = 0; v < 3; ++v) {
                    char *name = make(products[p], versions[v], &k_combos[n]);
                    bool want = n == g;
                    check(shimmy_release_glob_match(glob, name) == want, name);
                    if (k_combos[g].kind == SHIMMY_REL_PORTABLE) {
                        check(!(k_combos[n].kind == SHIMMY_REL_INSTALLER && shimmy_release_glob_match(glob, name)),
                              "a portable glob never matches an installer");
                    }
                    free(name);
                }
            }
        }
    }
    /* Even the loosest launcher pattern, any portable file, leaves installers alone. */
    for (size_t n = 0; n < COMBO_COUNT; ++n) {
        char *name = make("Game", "1.0", &k_combos[n]);
        check(shimmy_release_glob_match("*-Portable.*", name) == (k_combos[n].kind == SHIMMY_REL_PORTABLE),
              "loose portable glob");
        free(name);
    }
    check(!shimmy_release_glob_match("*-Portable.*", "SHA256SUMS"), "checksums are not portable");
    check(shimmy_release_glob_match("a?c*", "abcdef") && !shimmy_release_glob_match("a?c", "abcd") &&
              shimmy_release_glob_match("*", "") && shimmy_release_glob_match("a*b*c", "aXbYbZc") &&
              !shimmy_release_glob_match("a*b", "ac") && !shimmy_release_glob_match(NULL, "a"),
          "glob matcher");
    ShimmyReleaseError error;
    check(shimmy_release_glob(SHIMMY_REL_WINDOWS, SHIMMY_REL_X86_64, SHIMMY_REL_PORTABLE, SHIMMY_REL_EXE, NULL, 0,
                              &error) == 0 && error == SHIMMY_REL_ERR_EXT,
          "no glob for a file that does not exist");
}

static void hex_of(const void *data, size_t size, size_t chunk, char hex[65])
{
    ShimmySha256 ctx;
    shimmy_sha256_init(&ctx);
    const unsigned char *p = (const unsigned char *)data;
    while (size > 0) {
        size_t take = size < chunk ? size : chunk;
        shimmy_sha256_update(&ctx, p, take);
        p += take;
        size -= take;
    }
    shimmy_sha256_hex(&ctx, hex);
}

static void hashing(void)
{
    char hex[65];
    hex_of("", 0, 1, hex);
    check(same(hex, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"), "sha256 empty");
    hex_of("abc", 3, 3, hex);
    check(same(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"), "sha256 abc");
    const char two[] = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    hex_of(two, strlen(two), 7, hex);
    check(same(hex, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"), "sha256 two blocks");
    char *million = (char *)malloc(1000000);
    check(million != NULL, "allocation");
    memset(million, 'a', 1000000);
    hex_of(million, 1000000, 4096, hex);
    check(same(hex, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"), "sha256 million");
    char again[65];
    hex_of(million, 1000000, 1000000, again);
    check(same(hex, again), "chunking does not change the hash");
    free(million);
    check(shimmy_sha256_hex_ok(hex) && !shimmy_sha256_hex_ok("ABC") && !shimmy_sha256_hex_ok(NULL) &&
              !shimmy_sha256_hex_ok("cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0a"),
          "hash shape");
    char upper[65];
    memcpy(upper, hex, sizeof upper);
    upper[0] = 'C';
    check(!shimmy_sha256_hex_ok(upper), "hash is lowercase");

    char line[160];
    size_t len = shimmy_release_checksum_line(hex, "Game-1.0-Windows-x86_64-Installer.exe", line, sizeof line);
    check(len == strlen(line) && len == 64 + 2 + strlen("Game-1.0-Windows-x86_64-Installer.exe") + 1, "sums line");
    check(strncmp(line + 64, "  Game", 6) == 0 && line[len - 1] == '\n', "sums line shape");
    check(shimmy_release_checksum_line("zz", "a", NULL, 0) == 0 && shimmy_release_checksum_line(hex, "a|b", NULL, 0) == 0,
          "sums line refusals");
}

#define H1 "1111111111111111111111111111111111111111111111111111111111111111"
#define H2 "2222222222222222222222222222222222222222222222222222222222222222"

#define EXE "Game-1.0-Windows-x86_64-Installer.exe"
#define ZIP "Game-1.0-Windows-x86_64-Portable.zip"
#define PROVIDER SHIMMY_ATTEST_PROVIDER "\n"
#define LINE_EXE H1 "  " EXE "  verified\n"
#define LINE_ZIP H2 "  " ZIP "  verified\n"

static void receipts(void)
{
    ShimmyScanFile files[] = {{EXE, H1}, {ZIP, H2}};
    size_t bad = 99;
    const char *clean = PROVIDER LINE_EXE LINE_ZIP "Attestation: https://github.com/example/game/attestations/12345\n";
    check(shimmy_attestation_verify(clean, files, 2, &bad) == SHIMMY_ATTEST_OK, "clean receipt");
    check(same(SHIMMY_ATTEST_PROVIDER, "Provider: GitHub Artifact Attestations"), "provider header");

    /* Carriage returns, a bundle line, blank lines and unrelated lines do not matter. */
    const char *crlf = "Provider: GitHub Artifact Attestations\r\n\r\n" H1 "  " EXE "  verified\r\nsigned by a workflow\r\n"
                       H2 "  " ZIP "  verified\r\nBundle: attestation.sigstore.json\r\n";
    check(shimmy_attestation_verify(crlf, files, 2, &bad) == SHIMMY_ATTEST_OK, "crlf receipt with a bundle file");
    check(shimmy_attestation_verify(PROVIDER LINE_ZIP LINE_EXE "attestation: id-7\n", files, 2, NULL) ==
              SHIMMY_ATTEST_OK,
          "file order and label case do not matter");

    /* The provider header comes first and reads exactly. */
    check(shimmy_attestation_verify(LINE_EXE LINE_ZIP "Attestation: 1\n", files, 2, &bad) == SHIMMY_ATTEST_ERR_PROVIDER,
          "no provider header");
    check(shimmy_attestation_verify("Provider: Something Else\n" LINE_EXE LINE_ZIP "Attestation: 1\n", files, 2,
                                    &bad) == SHIMMY_ATTEST_ERR_PROVIDER,
          "another provider");
    check(shimmy_attestation_verify("", files, 2, &bad) == SHIMMY_ATTEST_ERR_PROVIDER, "empty receipt");
    check(shimmy_attestation_verify("\n\n", files, 2, &bad) == SHIMMY_ATTEST_ERR_PROVIDER, "blank receipt");

    /* Error lines refuse the receipt, wherever they sit. */
    check(shimmy_attestation_verify(PROVIDER LINE_EXE LINE_ZIP "Attestation: 1\nError: no attestations found\n", files, 2,
                                    &bad) == SHIMMY_ATTEST_ERR_ERROR,
          "error line");
    check(shimmy_attestation_verify(PROVIDER "error: failed to verify\n" LINE_EXE LINE_ZIP "Attestation: 1\n", files, 2,
                                    &bad) == SHIMMY_ATTEST_ERR_ERROR,
          "error line in any case");

    /* Every file needs its exact digest and the status verified. */
    check(shimmy_attestation_verify(PROVIDER LINE_EXE "Attestation: 1\n", files, 2, &bad) == SHIMMY_ATTEST_ERR_MISSING &&
              bad == 1,
          "a file the receipt leaves out");
    check(shimmy_attestation_verify(PROVIDER H2 "  " EXE "  verified\n" LINE_ZIP "Attestation: 1\n", files, 2, &bad) ==
                  SHIMMY_ATTEST_ERR_DIGEST &&
              bad == 0,
          "another digest");
    check(shimmy_attestation_verify(PROVIDER LINE_EXE LINE_ZIP H2 "  " ZIP "  verified\n" H1 "  " ZIP "  verified\n"
                                    "Attestation: 1\n",
                                    files, 2, &bad) == SHIMMY_ATTEST_ERR_DIGEST &&
              bad == 1,
          "a good line does not hide a wrong one");
    check(shimmy_attestation_verify(PROVIDER H1 "  " EXE "  failed\n" LINE_ZIP "Attestation: 1\n", files, 2, &bad) ==
                  SHIMMY_ATTEST_ERR_STATUS &&
              bad == 0,
          "a status that is not verified");
    check(shimmy_attestation_verify(PROVIDER H1 "  " EXE "  Verified\n" LINE_ZIP "Attestation: 1\n", files, 2, &bad) ==
              SHIMMY_ATTEST_ERR_STATUS,
          "the status is lower case verified");
    /* A name that only ends the same way is another file. */
    check(shimmy_attestation_verify(PROVIDER H1 "  x-" EXE "  verified\n" LINE_ZIP "Attestation: 1\n", files, 2, &bad) ==
                  SHIMMY_ATTEST_ERR_MISSING &&
              bad == 0,
          "a longer name is not a match");
    check(shimmy_attestation_verify(PROVIDER H1 "  dist/" EXE "  verified\n" LINE_ZIP "Attestation: 1\n", files, 2,
                                    &bad) == SHIMMY_ATTEST_ERR_MISSING,
          "a path is not a name");
    check(shimmy_attestation_verify(PROVIDER H1 " " EXE "  verified\n" LINE_ZIP "Attestation: 1\n", files, 2, NULL) ==
              SHIMMY_ATTEST_ERR_MISSING,
          "one space between digest and name is not a file line");
    check(shimmy_attestation_verify(PROVIDER H1 "  " EXE "\n" LINE_ZIP "Attestation: 1\n", files, 2, NULL) ==
              SHIMMY_ATTEST_ERR_FORMAT,
          "a file line with no status");
    check(shimmy_attestation_verify(PROVIDER "ABCDEF1111111111111111111111111111111111111111111111111111111111  " EXE
                                    "  verified\n" LINE_EXE LINE_ZIP "Attestation: 1\n",
                                    files, 2, NULL) == SHIMMY_ATTEST_OK,
          "an upper case digest line is not a file line and is left alone");

    /* The bundle or id must be there and not empty. */
    check(shimmy_attestation_verify(PROVIDER LINE_EXE LINE_ZIP, files, 2, &bad) == SHIMMY_ATTEST_ERR_BUNDLE,
          "no bundle");
    check(shimmy_attestation_verify(PROVIDER LINE_EXE LINE_ZIP "Attestation:\n", files, 2, &bad) ==
              SHIMMY_ATTEST_ERR_BUNDLE,
          "empty attestation");
    check(shimmy_attestation_verify(PROVIDER LINE_EXE LINE_ZIP "Attestation:   \nBundle: \n", files, 2, &bad) ==
              SHIMMY_ATTEST_ERR_BUNDLE,
          "blank attestation and bundle");

    ShimmyScanFile bad_hash[] = {{"a.zip", "ABC"}};
    check(shimmy_attestation_verify(clean, bad_hash, 1, &bad) == SHIMMY_ATTEST_ERR_HASH && bad == 0, "bad hash");
    ShimmyScanFile bad_name[] = {{EXE, H1}, {"a|b.zip", H2}};
    check(shimmy_attestation_verify(clean, bad_name, 2, &bad) == SHIMMY_ATTEST_ERR_HASH && bad == 1, "bad name");
    check(shimmy_attestation_verify(NULL, files, 2, NULL) == SHIMMY_ATTEST_ERR_ARGUMENT &&
              shimmy_attestation_verify(clean, files, 0, NULL) == SHIMMY_ATTEST_ERR_ARGUMENT &&
              shimmy_attestation_verify(clean, NULL, 2, NULL) == SHIMMY_ATTEST_ERR_ARGUMENT,
          "receipt arguments");

    check(shimmy_attestation_error_text(SHIMMY_ATTEST_ERR_BUNDLE)[0] != '\0' &&
              shimmy_attestation_error_text(SHIMMY_ATTEST_ERR_MISSING)[0] != '\0',
          "attestation error text");
    check(shimmy_scan_error_text(SHIMMY_SCAN_ERR_HASH)[0] != '\0', "scan error text");
}

#define SCANNER SHIMMY_YARAX_SCANNER "\n"
#define YLINE_EXE H1 "  " EXE "  clean\n"
#define YLINE_ZIP H2 "  " ZIP "  clean\n"
#define YTAIL "Matches: 0\nErrors: 0\n"

static void yarax_receipts(void)
{
    ShimmyScanFile files[] = {{EXE, H1}, {ZIP, H2}};
    size_t bad = 99;
    const char *clean = SCANNER "Ruleset: YARA-Forge core 20260101\n" YLINE_EXE YLINE_ZIP YTAIL;
    check(shimmy_yarax_verify(clean, files, 2, &bad) == SHIMMY_YARAX_OK, "clean yarax receipt");
    check(same(SHIMMY_YARAX_SCANNER, "Scanner: YARA-X"), "scanner header");
    check(shimmy_yarax_verify(SCANNER YLINE_ZIP YLINE_EXE YTAIL, files, 2, NULL) == SHIMMY_YARAX_OK, "any file order");
    check(shimmy_yarax_verify(SCANNER YLINE_EXE YLINE_ZIP "matches: 0\r\nERRORS:   0\r\n", files, 2, NULL) ==
              SHIMMY_YARAX_OK,
          "counts in any case with crlf");
    check(shimmy_yarax_verify(SCANNER YLINE_EXE YLINE_ZIP YTAIL, files, 1, NULL) == SHIMMY_YARAX_ERR_EXTRA,
          "a listed file outside the release");

    check(shimmy_yarax_verify(YLINE_EXE YLINE_ZIP YTAIL, files, 2, NULL) == SHIMMY_YARAX_ERR_SCANNER, "no scanner header");
    check(shimmy_yarax_verify("Scanner: Other\n" YLINE_EXE YLINE_ZIP YTAIL, files, 2, NULL) == SHIMMY_YARAX_ERR_SCANNER,
          "another scanner");
    check(shimmy_yarax_verify(PROVIDER YLINE_EXE YLINE_ZIP YTAIL, files, 2, NULL) == SHIMMY_YARAX_ERR_SCANNER,
          "an attestation header is not a scanner header");
    check(shimmy_yarax_verify("", files, 2, NULL) == SHIMMY_YARAX_ERR_SCANNER, "empty receipt");

    check(shimmy_yarax_verify(SCANNER YLINE_EXE YLINE_ZIP YTAIL "Match: Win_Trojan " ZIP "\n", files, 2, NULL) ==
              SHIMMY_YARAX_ERR_MATCH,
          "a match line");
    check(shimmy_yarax_verify(SCANNER YLINE_EXE YLINE_ZIP "Matches: 1\nErrors: 0\n", files, 2, NULL) ==
              SHIMMY_YARAX_ERR_MATCH,
          "a match count");
    check(shimmy_yarax_verify(SCANNER YLINE_EXE YLINE_ZIP "Matches: 00\nErrors: 0\n", files, 2, NULL) ==
              SHIMMY_YARAX_ERR_MATCH,
          "a match count that is not exactly 0");
    check(shimmy_yarax_verify(SCANNER YLINE_EXE YLINE_ZIP YTAIL "Error: cannot read file\n", files, 2, NULL) ==
              SHIMMY_YARAX_ERR_ERROR,
          "an error line");
    check(shimmy_yarax_verify(SCANNER YLINE_EXE YLINE_ZIP "Matches: 0\nErrors: 2\n", files, 2, NULL) ==
              SHIMMY_YARAX_ERR_ERROR,
          "an error count");

    check(shimmy_yarax_verify(SCANNER YLINE_EXE YTAIL, files, 2, &bad) == SHIMMY_YARAX_ERR_MISSING && bad == 1,
          "a file the receipt lacks");
    check(shimmy_yarax_verify(SCANNER H2 "  " EXE "  clean\n" YLINE_ZIP YTAIL, files, 2, &bad) == SHIMMY_YARAX_ERR_DIGEST &&
              bad == 0,
          "another digest");
    check(shimmy_yarax_verify(SCANNER YLINE_EXE YLINE_ZIP H2 "  " ZIP "  clean\n" YTAIL, files, 2, &bad) ==
              SHIMMY_YARAX_ERR_FORMAT && bad == 1,
          "a file listed twice");
    check(shimmy_yarax_verify(SCANNER H1 "  " EXE "  match\n" YLINE_ZIP YTAIL, files, 2, &bad) == SHIMMY_YARAX_ERR_STATUS &&
              bad == 0,
          "a file that is not clean");
    check(shimmy_yarax_verify(SCANNER H1 "  " EXE "  Clean\n" YLINE_ZIP YTAIL, files, 2, NULL) == SHIMMY_YARAX_ERR_STATUS,
          "status is exact");
    check(shimmy_yarax_verify(SCANNER H1 "  " EXE "  verified\n" YLINE_ZIP YTAIL, files, 2, NULL) ==
              SHIMMY_YARAX_ERR_STATUS,
          "an attestation status is not clean");
    check(shimmy_yarax_verify(SCANNER H1 "  x-" EXE "  clean\n" YLINE_ZIP YTAIL, files, 2, &bad) ==
              SHIMMY_YARAX_ERR_MISSING && bad == 0,
          "a prefixed name is not the file");
    check(shimmy_yarax_verify(SCANNER H1 "  dist/" EXE "  clean\n" YLINE_ZIP YTAIL, files, 2, &bad) ==
              SHIMMY_YARAX_ERR_MISSING && bad == 0,
          "a path is not the file name");
    check(shimmy_yarax_verify(SCANNER H1 " " EXE "  clean\n" YLINE_ZIP YTAIL, files, 2, NULL) == SHIMMY_YARAX_ERR_MISSING,
          "a single space is not a file line");
    check(shimmy_yarax_verify(SCANNER H1 "  " EXE "\n" YLINE_ZIP YTAIL, files, 2, NULL) == SHIMMY_YARAX_ERR_FORMAT,
          "a file line with no status");

    check(shimmy_yarax_verify(SCANNER YLINE_EXE YLINE_ZIP, files, 2, NULL) == SHIMMY_YARAX_ERR_SUMMARY, "no counts");
    check(shimmy_yarax_verify(SCANNER YLINE_EXE YLINE_ZIP "Matches: 0\n", files, 2, NULL) == SHIMMY_YARAX_ERR_SUMMARY,
          "no error count");
    check(shimmy_yarax_verify(SCANNER YLINE_EXE YLINE_ZIP "Errors: 0\n", files, 2, NULL) == SHIMMY_YARAX_ERR_SUMMARY,
          "no match count");
    check(shimmy_yarax_verify(SCANNER YLINE_EXE YLINE_ZIP "Matches:\nErrors: 0\n", files, 2, NULL) ==
              SHIMMY_YARAX_ERR_MATCH,
          "empty counts");

    ShimmyScanFile bad_hash[] = {{EXE, "ABC"}};
    ShimmyScanFile bad_name[] = {{EXE, H1}, {"a|b.zip", H2}};
    check(shimmy_yarax_verify(clean, bad_hash, 1, &bad) == SHIMMY_YARAX_ERR_HASH && bad == 0, "bad hash");
    check(shimmy_yarax_verify(clean, bad_name, 2, &bad) == SHIMMY_YARAX_ERR_HASH && bad == 1, "bad name");
    check(shimmy_yarax_verify(NULL, files, 2, NULL) == SHIMMY_YARAX_ERR_ARGUMENT &&
              shimmy_yarax_verify(clean, files, 0, NULL) == SHIMMY_YARAX_ERR_ARGUMENT &&
              shimmy_yarax_verify(clean, NULL, 2, NULL) == SHIMMY_YARAX_ERR_ARGUMENT,
          "yarax arguments");

    /* The two receipts never stand in for each other. */
    check(shimmy_attestation_verify(clean, files, 2, NULL) == SHIMMY_ATTEST_ERR_PROVIDER, "a yarax receipt is no attestation");
    check(shimmy_yarax_verify(SCANNER LINE_EXE LINE_ZIP YTAIL, files, 2, NULL) == SHIMMY_YARAX_ERR_STATUS,
          "an attestation line is no clean line");

    check(shimmy_yarax_error_text(SHIMMY_YARAX_ERR_MATCH)[0] != '\0' &&
              shimmy_yarax_error_text(SHIMMY_YARAX_ERR_EXTRA)[0] != '\0' &&
              shimmy_yarax_error_text(SHIMMY_YARAX_ERR_SUMMARY)[0] != '\0',
          "yarax error text");
}

static size_t count_of(const char *text, const char *needle)
{
    size_t n = 0;
    for (const char *p = strstr(text, needle); p; p = strstr(p + 1, needle)) {
        ++n;
    }
    return n;
}

static void table(void)
{
    const char *badge = "https://img.shields.io/badge/Attestation-Verified-brightgreen";
    ShimmyScanFile files[] = {{"Game-1.0-Windows-x86_64-Installer.exe", H1}, {"Game-1.0-Windows-x86_64-Portable.zip", H2}};
    ShimmyScanError error;
    size_t bad = 0;
    size_t need = shimmy_scan_table(files, 2, badge, NULL, 0, &error, &bad);
    check(need > 0 && error == SHIMMY_SCAN_OK, "table measures");
    char *text = (char *)malloc(need + 1);
    check(text && shimmy_scan_table(files, 2, badge, text, need + 1, &error, &bad) == need, "table writes");
    const char *expect =
        "| File | Result | SHA-256 |\n| --- | --- | --- |\n"
        "| `Game-1.0-Windows-x86_64-Installer.exe` | ![Clean](https://img.shields.io/badge/Attestation-Verified-brightgreen) | `" H1 "` |\n"
        "| `Game-1.0-Windows-x86_64-Portable.zip` | ![Clean](https://img.shields.io/badge/Attestation-Verified-brightgreen) | `" H2 "` |\n";
    check(same(text, expect), "table text");

    /* Nothing in the table is clickable. */
    check(count_of(text, "](") == 2 && count_of(text, "![Clean](") == 2, "only the two badge images hold a target");
    check(strstr(text, "[![") == NULL && strstr(text, "<a") == NULL && strstr(text, "href") == NULL &&
              strstr(text, "<img") == NULL,
          "no link wrapper");
    check(count_of(text, "`") == 8, "names and hashes are code spans");
    check(strstr(text, "](http://") == NULL && count_of(text, "](https://") == 2, "a badge target is https");
    free(text);

    /* A short buffer never overruns. */
    char small[16];
    memset(small, 'x', sizeof small);
    check(shimmy_scan_table(files, 2, badge, small, 10, &error, &bad) == need && small[9] == '\0' && small[10] == 'x',
          "short buffer");

    ShimmyScanFile ticks[] = {{"a`b.zip", H1}};
    check(shimmy_scan_table(ticks, 1, badge, NULL, 0, &error, &bad) == 0 && error == SHIMMY_SCAN_ERR_HASH && bad == 0,
          "backtick in a name");
    ShimmyScanFile pipe[] = {{"a|b.zip", H1}};
    check(shimmy_scan_table(pipe, 1, badge, NULL, 0, &error, NULL) == 0, "pipe in a name");
    ShimmyScanFile newline[] = {{"a\nb.zip", H1}};
    check(shimmy_scan_table(newline, 1, badge, NULL, 0, &error, NULL) == 0, "newline in a name");
    ShimmyScanFile upper[] = {{"a.zip", "ABCDEF1111111111111111111111111111111111111111111111111111111111"}};
    check(shimmy_scan_table(upper, 1, badge, NULL, 0, &error, NULL) == 0 && error == SHIMMY_SCAN_ERR_HASH,
          "uppercase hash");
    check(shimmy_scan_table(files, 2, "http://example.com/a.svg", NULL, 0, &error, NULL) == 0 &&
              error == SHIMMY_SCAN_ERR_ARGUMENT,
          "badge over http");
    check(shimmy_scan_table(files, 2, "https://example.com/a).svg", NULL, 0, &error, NULL) == 0, "badge with a paren");
    check(shimmy_scan_table(files, 2, "https://example.com/a b.svg", NULL, 0, &error, NULL) == 0, "badge with a space");
    check(shimmy_scan_table(files, 2, NULL, NULL, 0, &error, NULL) == 0 &&
              shimmy_scan_table(files, 0, badge, NULL, 0, &error, NULL) == 0 &&
              shimmy_scan_table(NULL, 2, badge, NULL, 0, &error, NULL) == 0,
          "table arguments");

    /* No fixed row limit: a thousand rows. */
    size_t rows = 1000;
    ShimmyScanFile *many = (ShimmyScanFile *)calloc(rows, sizeof *many);
    check(many != NULL, "allocation");
    for (size_t i = 0; i < rows; ++i) {
        many[i] = files[i % 2];
    }
    size_t big = shimmy_scan_table(many, rows, badge, NULL, 0, &error, NULL);
    char *all = (char *)malloc(big + 1);
    check(all && shimmy_scan_table(many, rows, badge, all, big + 1, &error, NULL) == big && count_of(all, "![Clean](") == rows,
          "a thousand rows");
    free(all);
    free(many);
}

int main(void)
{
    names();
    parsing();
    globs();
    hashing();
    receipts();
    yarax_receipts();
    table();
    printf("release: %d checks passed\n", g_checks);
    return 0;
}
