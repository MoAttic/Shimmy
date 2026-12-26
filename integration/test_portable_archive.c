/* SPDX-License-Identifier: MIT */

#include "shimmy/desktop.h"
#include "shimmy/paths.h"
#include "shimmy/release.h"
#include "shimmy_fs.h"
#include "must_format.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static int g_checks;

static void check(bool cond, const char *msg)
{
    ++g_checks;
    if (!cond) {
        (void)fprintf(stderr, "FAIL: %s\n", msg);
        exit(1);
    }
}

static void put(const char *path, const char *text)
{
    FILE *f = fopen(path, "wb");
    check(f != NULL, "open for write");
    (void)fputs(text, f);
    must_close(f);
}

static bool read_text(const char *path, char *out, size_t cap)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        return false;
    }
    size_t n = fread(out, 1, cap - 1, f);
    must_close(f);
    out[n] = '\0';
    return true;
}

static bool exists(const char *path)
{
    return access(path, F_OK) == 0;
}

static int run(const char *cmd)
{
    /* The commands are written here and run the packaging script the way a build does. */
    /* NOLINTNEXTLINE(bugprone-command-processor,cert-env33-c,clang-analyzer-optin.taint.GenericTaint) */
    int rc = system(cmd);
    return (rc != -1 && WIFEXITED(rc)) ? WEXITSTATUS(rc) : -1;
}

static const char *g_cmake;
static const char *g_script;
static const char *g_license;
static char g_work[512];

/* Runs the packaging script. extra holds more -D options. Answers the exit code. */
static int package(const char *platform, const char *version, const char *binary, const char *extra, const char *out)
{
    char cmd[4096];
    must_format(cmd, sizeof cmd,
                "\"%s\" -DPRODUCT=Game -DVERSION=%s -DPLATFORM=%s -DBINARY=\"%s\" -DLICENSE=\"%s\" "
                "-DOUTPUT_DIR=\"%s\" %s -P \"%s\" > \"%s/script.log\" 2>&1",
                g_cmake, version, platform, binary, g_license, out, extra, g_script, g_work);
    return run(cmd);
}

/* Lists the archive entries into list.txt and answers the entry count. */
static int list_entries(const char *archive, char *names, size_t cap)
{
    char cmd[2048];
    char list[640];
    must_format(list, sizeof list, "%s/list.txt", g_work);
    must_format(cmd, sizeof cmd, "\"%s\" -E tar tf \"%s\" > \"%s\" 2>&1", g_cmake, archive, list);
    check(run(cmd) == 0, "list the archive");
    check(read_text(list, names, cap), "read the listing");
    int count = 0;
    for (const char *p = names; *p; ++p) {
        if (*p == '\n') {
            ++count;
        }
    }
    return count;
}

static void unpack(const char *archive, const char *dir)
{
    char cmd[2048];
    char err[256];
    shimmy_fs_remove_tree(dir, NULL, 0);
    check(shimmy_desktop_mkdir_p(dir, err, sizeof err), "make the unpack folder");
    must_format(cmd, sizeof cmd, "cd \"%s\" && \"%s\" -E tar xf \"%s\" > /dev/null 2>&1", dir, g_cmake, archive);
    check(run(cmd) == 0, "unpack the archive");
}

static void expect_entry(const char *names, const char *entry)
{
    char want[256];
    must_format(want, sizeof want, "%s\n", entry);
    bool hit = strncmp(names, want, strlen(want)) == 0;
    char line[256];
    must_format(line, sizeof line, "\n%s\n", entry);
    hit = hit || strstr(names, line) != NULL;
    check(hit, entry);
}

static void check_name(const char *file, ShimmyReleasePlatform platform, ShimmyReleaseExt ext)
{
    ShimmyReleaseName parsed;
    check(shimmy_release_parse(file, &parsed) == SHIMMY_REL_OK, "the archive name parses with shimmy_release");
    check(parsed.platform == platform, "platform in the name");
    check(parsed.arch == SHIMMY_REL_X86_64, "arch in the name");
    check(parsed.kind == SHIMMY_REL_PORTABLE, "kind in the name is Portable");
    check(parsed.ext == ext, "extension in the name");
    check(parsed.product_len == 4 && strncmp(parsed.product, "Game", 4) == 0, "product in the name");
    check(parsed.version_len == 5 && strncmp(parsed.version, "1.2.3", 5) == 0, "version in the name");

    char want[256];
    check(shimmy_release_make("Game", "1.2.3", platform, SHIMMY_REL_X86_64, SHIMMY_REL_PORTABLE, ext, want,
                              sizeof want, NULL) > 0,
          "shimmy_release names the archive");
    check(strcmp(file, want) == 0, "the file name equals shimmy_release_make output");
}

static void check_contents(const char *archive, const char *binary_name, const char *binary_text, const char *dir)
{
    char names[1024];
    check(list_entries(archive, names, sizeof names) == 4, "the archive holds exactly four files");
    expect_entry(names, binary_name);
    expect_entry(names, "portable.txt");
    expect_entry(names, "README.txt");
    expect_entry(names, "LICENSE");

    unpack(archive, dir);
    char path[1024];
    char text[4096];
    char want[4096];
    must_format(path, sizeof path, "%s/%s", dir, binary_name);
    check(read_text(path, text, sizeof text) && strcmp(text, binary_text) == 0, "the clean binary is packed as is");
    must_format(path, sizeof path, "%s/LICENSE", dir);
    check(read_text(path, text, sizeof text) && read_text(g_license, want, sizeof want) && strcmp(text, want) == 0,
          "LICENSE is packed as is");

    /* portable.txt is the very marker the game writes and reads. */
    char err[128];
    char ref[1024];
    must_format(ref, sizeof ref, "%s/marker-ref", g_work);
    shimmy_fs_remove_tree(ref, NULL, 0);
    check(shimmy_desktop_mkdir_p(ref, err, sizeof err), "make the marker reference folder");
    check(shimmy_paths_write_portable_marker(ref, err, sizeof err), "write the reference marker");
    char ref_file[1100];
    must_format(ref_file, sizeof ref_file, "%s/portable.txt", ref);
    must_format(path, sizeof path, "%s/portable.txt", dir);
    check(read_text(path, text, sizeof text) && read_text(ref_file, want, sizeof want) && strcmp(text, want) == 0,
          "portable.txt matches shimmy_paths_write_portable_marker");
    check(shimmy_paths_detect_mode(dir) == SHIMMY_INSTALL_PORTABLE, "the unpacked folder is a portable install");
}

static void test_linux_archive(void)
{
    char out[640], bin[640], dir[640], archive[1024];
    must_format(out, sizeof out, "%s/linux-out", g_work);
    must_format(bin, sizeof bin, "%s/game", g_work);
    must_format(dir, sizeof dir, "%s/linux-unpacked", g_work);
    put(bin, "ELF clean binary");
    chmod(bin, 0755);
    check(package("linux", "1.2.3", bin, "-DTITLE=\"Game Title\"", out) == 0, "package the Linux archive");
    must_format(archive, sizeof archive, "%s/Game-1.2.3-Linux-x86_64-Portable.tar.gz", out);
    check(exists(archive), "the canonical Linux file exists");
    check_name("Game-1.2.3-Linux-x86_64-Portable.tar.gz", SHIMMY_REL_LINUX, SHIMMY_REL_TAR_GZ);
    check_contents(archive, "game", "ELF clean binary", dir);

    char path[1024];
    char text[4096];
    must_format(path, sizeof path, "%s/README.txt", dir);
    check(read_text(path, text, sizeof text), "read the default README");
    check(strstr(text, "Game Title 1.2.3 Portable") != NULL, "the default README names the title and version");
    check(strstr(text, "portable.txt") != NULL, "the default README explains the marker");

    struct stat st;
    must_format(path, sizeof path, "%s/game", dir);
    check(stat(path, &st) == 0 && (st.st_mode & 0100) != 0, "the Linux binary keeps its execute bit");
    char cmd[1024];
    must_format(cmd, sizeof cmd, "[ \"$(ls -A \"%s\")\" = Game-1.2.3-Linux-x86_64-Portable.tar.gz ]", out);
    check(run(cmd) == 0, "the output folder holds the archive alone, with no staging folder");
}

static void test_windows_archive_with_readme(void)
{
    char out[640], bin[640], dir[640], archive[1024], readme[640], extra[800];
    must_format(out, sizeof out, "%s/windows-out", g_work);
    must_format(bin, sizeof bin, "%s/game.exe", g_work);
    must_format(readme, sizeof readme, "%s/README.src", g_work);
    must_format(dir, sizeof dir, "%s/windows-unpacked", g_work);
    put(bin, "MZ clean binary");
    put(readme, "Custom readme text\n");
    must_format(extra, sizeof extra, "-DREADME=\"%s\"", readme);
    check(package("windows", "1.2.3", bin, extra, out) == 0, "package the Windows archive");
    must_format(archive, sizeof archive, "%s/Game-1.2.3-Windows-x86_64-Portable.zip", out);
    check(exists(archive), "the canonical Windows file exists");
    check_name("Game-1.2.3-Windows-x86_64-Portable.zip", SHIMMY_REL_WINDOWS, SHIMMY_REL_ZIP);
    check_contents(archive, "game.exe", "MZ clean binary", dir);

    char path[1024];
    char text[256];
    must_format(path, sizeof path, "%s/README.txt", dir);
    check(read_text(path, text, sizeof text) && strcmp(text, "Custom readme text\n") == 0,
          "a given README is packed as README.txt");
}

static void test_lower_case_names(void)
{
    char out[640], bin[640], archive[1024];
    must_format(out, sizeof out, "%s/lower-out", g_work);
    must_format(bin, sizeof bin, "%s/game", g_work);
    check(package("linux", "1.2.3", bin, "-DNAME_CASE=lower", out) == 0, "package a lower case Linux name");
    must_format(archive, sizeof archive, "%s/Game-1.2.3-linux-x86_64-portable.tar.gz", out);
    check(exists(archive), "the lower case Linux name exists");
    ShimmyReleaseName parsed;
    check(shimmy_release_parse("Game-1.2.3-linux-x86_64-portable.tar.gz", &parsed) == SHIMMY_REL_OK &&
              parsed.kind == SHIMMY_REL_PORTABLE && parsed.ext == SHIMMY_REL_TAR_GZ,
          "shimmy_release reads the lower case name as Portable");
    must_format(bin, sizeof bin, "%s/game.exe", g_work);
    check(package("windows", "1.2.3", bin, "-DNAME_CASE=lower", out) == 0, "package a lower case Windows name");
    must_format(archive, sizeof archive, "%s/Game-1.2.3-windows-x86_64-portable.zip", out);
    check(exists(archive), "the lower case Windows name exists");
    check(package("windows", "1.2.3", bin, "-DNAME_CASE=shouting", out) != 0, "an unknown NAME_CASE is refused");
}

static void test_package_refusals(void)
{
    char out[640], bin[640], missing[640];
    must_format(out, sizeof out, "%s/refused-out", g_work);
    must_format(bin, sizeof bin, "%s/game", g_work);
    must_format(missing, sizeof missing, "%s/no-such-binary", g_work);
    check(package("macos", "1.2.3", bin, "", out) != 0, "an unknown platform is refused");
    check(package("linux", "v1.2.3", bin, "", out) != 0, "a version without a leading digit is refused");
    check(package("linux", "1.2.3", missing, "", out) != 0, "a missing binary is refused");
    char no_readme[800];
    must_format(no_readme, sizeof no_readme, "-DREADME=\"%s\"", missing);
    check(package("linux", "1.2.3", bin, no_readme, out) != 0, "a README that is not there is refused");
    check(package("linux", "1.2.3", bin, "-DARCH=mips64", out) != 0, "an unsupported arch is refused");
    check(package("linux", "1.2.3", bin, "-DARCH=x86_64", out) == 0, "x86_64 is accepted");
    check(package("linux", "1.2.3", bin, "-DARCH=x86", out) == 0, "x86 is accepted");
    check(package("linux", "1.2.3", bin, "-DARCH=arm64", out) == 0, "arm64 is accepted");
    check(package("linux", "1.2.3", bin, "-DARCH=armv7", out) == 0, "armv7 is accepted");
    char arch_file[1024];
    must_format(arch_file, sizeof arch_file, "%s/Game-1.2.3-Linux-x86-Portable.tar.gz", out);
    check(exists(arch_file), "x86 archive exists");
    must_format(arch_file, sizeof arch_file, "%s/Game-1.2.3-Linux-arm64-Portable.tar.gz", out);
    check(exists(arch_file), "arm64 archive exists");
    must_format(arch_file, sizeof arch_file, "%s/Game-1.2.3-Linux-armv7-Portable.tar.gz", out);
    check(exists(arch_file), "armv7 archive exists");
    char none[1024];
    must_format(none, sizeof none, "%s/Game-v1.2.3-Linux-x86_64-Portable.tar.gz", out);
    check(!exists(none), "a refused package leaves no archive");
}

int main(int argc, char **argv)
{
    check(argc >= 5, "usage: test cmake script license scratch");
    g_cmake = argv[1];
    g_script = argv[2];
    g_license = argv[3];
    must_format(g_work, sizeof g_work, "%s", argv[4]);
    char err[256];
    shimmy_fs_remove_tree(g_work, NULL, 0);
    check(shimmy_desktop_mkdir_p(g_work, err, sizeof err), "make the scratch folder");

    test_linux_archive();
    test_windows_archive_with_readme();
    test_lower_case_names();
    test_package_refusals();

    printf("test_shimmy_portable_archive: %d checks passed\n", g_checks);
    return 0;
}
