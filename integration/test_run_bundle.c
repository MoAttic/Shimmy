/* SPDX-License-Identifier: MIT */

#include "shimmy/desktop.h"
#include "shimmy_fs.h"
#include "must_format.h"

#include <dirent.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static void check(bool cond, const char *msg)
{
    if (!cond) {
        (void)fprintf(stderr, "FAIL: %s\n", msg);
        exit(1);
    }
}

static void write_file_str(const char *path, const char *content, unsigned mode)
{
    FILE *f = fopen(path, "wb");
    check(f != NULL, "open file for writing");
    (void)fputs(content, f);
    must_close(f);
    chmod(path, mode);
}

static bool read_file_str(const char *path, char *out, size_t cap)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        return false;
    }
    memset(out, 0, cap);
    bool read = fread(out, 1, cap - 1, f) > 0 || !ferror(f);
    must_close(f);
    return read;
}

static int run_cmd(const char *cmd)
{
    /* A .run bundle is a shell script, so a shell runs it here too. */
    /* NOLINTNEXTLINE(bugprone-command-processor,cert-env33-c) */
    int rc = system(cmd);
    if (rc == -1) {
        return -1;
    }
    return WIFEXITED(rc) ? WEXITSTATUS(rc) : -1;
}

/* Writes the file fNN with a body of its own into dir. */
static void write_numbered(const char *dir, int number)
{
    char file[768];
    char body[32];
    must_format(file, sizeof file, "%s/f%02d", dir, number);
    must_format(body, sizeof body, "body %d", number);
    write_file_str(file, body, 0644);
}

/* Packs one or two payloads as demo 1.2.3 and answers the exit code. */
static int pack(const char *packer, const char *out, const char *installer, const char *game, const char *payload,
                const char *second)
{
    char cmd[4096];
    int n = snprintf(cmd, sizeof cmd,
                     "\"%s\" --output \"%s\" --installer \"%s\" --game-bin \"%s\" --id demo --version 1.2.3 "
                     "--payload \"%s\" 2>/dev/null",
                     packer, out, installer, game, payload);
    if (second && n > 0 && (size_t)n < sizeof cmd) {
        must_format(cmd + n, sizeof cmd - (size_t)n, " --payload \"%s\"", second);
    }
    return run_cmd(cmd);
}

int main(int argc, char **argv)
{
    check(argc >= 3, "usage: integration_run_bundle <shimmy_pack_run> <scratch folder>");
    const char *packer = argv[1];

    char err[256] = {0};
    char tmp_root[512];
    check(shimmy_fs_copy_path(tmp_root, sizeof tmp_root, argv[2]), "the scratch folder path fits");
    shimmy_fs_remove_tree(tmp_root, NULL, 0);
    check(shimmy_desktop_mkdir_p(tmp_root, err, sizeof err), "create tmp root");

    char inst_bin[640];
    char game_bin[640];
    char payload_dir[640];
    char payload_sub[700];
    char payload_file[768];
    char run_file[640];
    char extract_dir[640];

    must_format(inst_bin, sizeof inst_bin, "%s/demo_installer", tmp_root);
    must_format(game_bin, sizeof game_bin, "%s/demo_game", tmp_root);
    must_format(payload_dir, sizeof payload_dir, "%s/payload_src", tmp_root);
    must_format(payload_sub, sizeof payload_sub, "%s/assets", payload_dir);
    must_format(payload_file, sizeof payload_file, "%s/readme.txt", payload_sub);
    must_format(run_file, sizeof run_file, "%s/demo-1.0.0.run", tmp_root);
    must_format(extract_dir, sizeof extract_dir, "%s/extracted", tmp_root);

    check(shimmy_desktop_mkdir_p(payload_sub, err, sizeof err), "create payload sub dir");
    write_file_str(inst_bin, "#!/bin/sh\necho INSTALLER_RAN $SHIMMY_GAME_BIN\n", 0755);
    write_file_str(game_bin, "#!/bin/sh\necho CLEAN_GAME_BIN\n", 0755);
    write_file_str(payload_file, "SHIMMY_PAYLOAD_CONTENT_42\n", 0644);

    /* A compressible file the size of a small asset pack, so the gzip payload must beat the raw tar. */
    char big_file[768];
    must_format(big_file, sizeof big_file, "%s/filler.txt", payload_sub);
    FILE *bf = fopen(big_file, "wb");
    check(bf != NULL, "open filler for writing");
    for (int i = 0; i < 20000; ++i) {
        (void)fprintf(bf, "line %d of the shimmy filler payload, repeated text compresses well\n", i % 700);
    }
    must_close(bf);
    struct stat big_st;
    check(stat(big_file, &big_st) == 0, "stat filler");
    int64_t raw_total = (int64_t)big_st.st_size;

    char cmd[4096];
    int cn = snprintf(cmd, sizeof cmd,
                      "\"%s\" --output \"%s\" --installer \"%s\" --game-bin \"%s\" "
                      "--payload \"%s\" --id demo --version 1.2.3",
                      packer, run_file, inst_bin, game_bin, payload_dir);
    check(cn > 0 && (size_t)cn < sizeof cmd, "format pack command");
    check(run_cmd(cmd) == 0, "shimmy_pack_run exited 0");

    struct stat st;
    check(stat(run_file, &st) == 0 && (st.st_mode & 0111) != 0, ".run bundle is executable");
    check(st.st_size < raw_total / 4, ".run bundle is far smaller than the raw payload it carries");

    /* The payload is a deterministic gzip stream: mtime 0, XFL 2, OS 3, and gzip itself accepts it. */
    char payload_cmd[4096];
    must_format(payload_cmd, sizeof payload_cmd,
                "n=$(sed -n 's/^SHIMMY_PAYLOAD_BYTES=//p' \"%s\") && tail -c \"$n\" \"%s\" | gzip -t", run_file, run_file);
    check(run_cmd(payload_cmd) == 0, "the embedded payload passes gzip -t");
    must_format(payload_cmd, sizeof payload_cmd,
                "n=$(sed -n 's/^SHIMMY_PAYLOAD_BYTES=//p' \"%s\") && "
                "[ \"$(tail -c \"$n\" \"%s\" | head -c 10 | od -An -tx1 | tr -d ' \\n')\" = 1f8b0800000000000203 ]",
                run_file, run_file);
    check(run_cmd(payload_cmd) == 0, "the gzip header holds mtime 0 and OS 3");
    must_format(payload_cmd, sizeof payload_cmd,
                "n=$(sed -n 's/^SHIMMY_PAYLOAD_BYTES=//p' \"%s\") && "
                "[ \"$(tail -c \"$n\" \"%s\" | gzip -dc | wc -c)\" -gt \"$((n * 4))\" ]",
                run_file, run_file);
    check(run_cmd(payload_cmd) == 0, "the inflated tar is much larger than the stored payload");

    /* The same inputs pack to the same bytes. */
    char run_again[700];
    must_format(run_again, sizeof run_again, "%s/again.run", tmp_root);
    must_format(cmd, sizeof cmd,
                "\"%s\" --output \"%s\" --installer \"%s\" --game-bin \"%s\" "
                "--payload \"%s\" --id demo --version 1.2.3 2>/dev/null && cmp -s \"%s\" \"%s\"",
                packer, run_again, inst_bin, game_bin, payload_dir, run_file, run_again);
    check(run_cmd(cmd) == 0, "packing twice yields identical bytes");

    /* The order of creation never changes the bytes: the same tree made in reverse packs alike. */
    char tree_a[640], tree_b[640], order_a[700], order_b[700];
    must_format(tree_a, sizeof tree_a, "%s/order_a", tmp_root);
    must_format(tree_b, sizeof tree_b, "%s/order_b", tmp_root);
    must_format(order_a, sizeof order_a, "%s/order_a.run", tmp_root);
    must_format(order_b, sizeof order_b, "%s/order_b.run", tmp_root);
    check(shimmy_desktop_mkdir_p(tree_a, err, sizeof err) && shimmy_desktop_mkdir_p(tree_b, err, sizeof err),
          "create the ordered trees");
    for (int i = 0; i < 40; ++i) {
        write_numbered(tree_a, i);
        write_numbered(tree_b, 39 - i);
    }
    check(pack(packer, order_a, inst_bin, game_bin, tree_a, NULL) == 0, "pack the first tree");
    check(pack(packer, order_b, inst_bin, game_bin, tree_b, NULL) == 0, "pack the second tree");
    must_format(cmd, sizeof cmd, "cmp -s \"%s\" \"%s\"", order_a, order_b);
    check(run_cmd(cmd) == 0, "a tree packs to the same bytes whatever order its files were made in");
    must_format(cmd, sizeof cmd, "sed '/^__SHIMMY_PAYLOAD_BELOW__$/q' \"%s\" | grep -q 'shimmy: '", order_a);
    check(run_cmd(cmd) != 0, "the messages of the bundle name the game, not the library");

    /* Refusals: a payload that cannot be read, one name from two payloads, and no id or version. */
    char refused[700], broken[640], twin[640], twin_file[700], dangling[700];
    must_format(refused, sizeof refused, "%s/refused.run", tmp_root);
    must_format(broken, sizeof broken, "%s/broken_src", tmp_root);
    must_format(dangling, sizeof dangling, "%s/gone.bin", broken);
    check(shimmy_desktop_mkdir_p(broken, err, sizeof err), "create the broken payload");
    check(symlink("no-such-file", dangling) == 0, "create a dangling link");
    check(pack(packer, refused, inst_bin, game_bin, broken, NULL) == 1, "a payload file that is gone is refused");
    must_format(twin, sizeof twin, "%s/twin", tmp_root);
    must_format(twin_file, sizeof twin_file, "%s/f07", twin);
    check(shimmy_desktop_mkdir_p(twin, err, sizeof err), "create the twin payload");
    write_file_str(twin_file, "other", 0644);
    check(pack(packer, refused, inst_bin, game_bin, tree_a, twin) == 1, "two payloads with one file name are refused");
    must_format(cmd, sizeof cmd, "\"%s\" --output \"%s\" --installer \"%s\" --game-bin \"%s\" 2>/dev/null",
                packer, refused, inst_bin, game_bin);
    check(run_cmd(cmd) == 2, "a bundle without an id and a version is refused");
    check(stat(refused, &st) != 0, "a refused bundle leaves no file");

    /* The bundle ends with the exit code of its installer. */
    char failing[640];
    must_format(failing, sizeof failing, "%s/failing_installer", tmp_root);
    write_file_str(failing, "#!/bin/sh\nexit 7\n", 0755);
    check(pack(packer, order_a, failing, game_bin, tree_a, NULL) == 0, "pack a failing installer");
    check(run_cmd(order_a) == 7, "the exit code of the installer is kept");

    /* Verify --check passes */
    must_format(cmd, sizeof cmd, "\"%s\" --check >/dev/null", run_file);
    check(run_cmd(cmd) == 0, ".run --check passes integrity verification");

    /* Verify --extract roundtrip */
    must_format(cmd, sizeof cmd, "\"%s\" --extract \"%s\"", run_file, extract_dir);
    check(run_cmd(cmd) == 0, ".run --extract succeeds");

    char extracted_inst[768];
    char extracted_game[768];
    char extracted_payload[768];
    char extracted_manifest[768];
    must_format(extracted_inst, sizeof extracted_inst, "%s/installer/demo_installer", extract_dir);
    must_format(extracted_game, sizeof extracted_game, "%s/game/demo_game", extract_dir);
    must_format(extracted_payload, sizeof extracted_payload, "%s/payload/assets/readme.txt", extract_dir);
    must_format(extracted_manifest, sizeof extracted_manifest, "%s/SHIMMY_MANIFEST", extract_dir);

    char buf[512];
    check(stat(extracted_inst, &st) == 0 && (st.st_mode & 0111) != 0, "extracted installer is executable");
    check(stat(extracted_game, &st) == 0 && (st.st_mode & 0111) != 0, "extracted game binary is executable");
    char installer_dir[768];
    must_format(installer_dir, sizeof installer_dir, "%s/installer", extract_dir);
    int installer_entries = 0;
    DIR *dir = opendir(installer_dir);
    check(dir != NULL, "open the extracted installer folder");
    for (struct dirent *de = readdir(dir); de; de = readdir(dir)) {
        if (strcmp(de->d_name, ".") != 0 && strcmp(de->d_name, "..") != 0) {
            installer_entries++;
        }
    }
    closedir(dir);
    check(installer_entries == 1, "the installer folder holds only the installer binary");
    check(read_file_str(extracted_payload, buf, sizeof buf) &&
          strcmp(buf, "SHIMMY_PAYLOAD_CONTENT_42\n") == 0,
          "extracted payload file matches byte-for-byte");
    char extracted_big[768];
    must_format(extracted_big, sizeof extracted_big, "%s/payload/assets/filler.txt", extract_dir);
    must_format(cmd, sizeof cmd, "cmp -s \"%s\" \"%s\"", big_file, extracted_big);
    check(run_cmd(cmd) == 0, "the large payload file round trips byte for byte");
    check(read_file_str(extracted_manifest, buf, sizeof buf) &&
          strstr(buf, "game_id=demo\n") != NULL &&
          strstr(buf, "version=1.2.3\n") != NULL &&
          strstr(buf, "game_bin=demo_game\n") != NULL,
          "SHIMMY_MANIFEST metadata intact");

    /* Verify default self-extracting execution invokes embedded installer with SHIMMY_GAME_BIN */
    must_format(cmd, sizeof cmd, "\"%s\" | grep -q 'INSTALLER_RAN .*/game/demo_game'", run_file);
    check(run_cmd(cmd) == 0, ".run self-extraction launches embedded installer with clean game binary");

    /* Tamper with 1 byte in the embedded payload and confirm --check fails */
    FILE *tf = fopen(run_file, "r+b");
    check(tf != NULL, "open .run for tamper test");
    check(fseek(tf, -1500, SEEK_END) == 0, "seek into payload");
    int c = fgetc(tf);
    check(c != EOF, "read byte");
    check(fseek(tf, -1, SEEK_CUR) == 0, "seek back 1 byte");
    (void)fputc((int)(((unsigned)c ^ 0x55u) & 0xFFu), tf);
    must_close(tf);

    must_format(cmd, sizeof cmd, "\"%s\" --check >/dev/null 2>&1", run_file);
    check(run_cmd(cmd) != 0, "tampered .run fails integrity check");

    shimmy_fs_remove_tree(tmp_root, NULL, 0);
    puts("shimmy_run_bundle tests passed.");
    return 0;
}
