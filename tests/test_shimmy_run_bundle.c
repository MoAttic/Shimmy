/* SPDX-License-Identifier: MIT */
#define _POSIX_C_SOURCE 200809L

#include "shimmy/desktop.h"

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
        fprintf(stderr, "FAIL: %s\n", msg);
        exit(1);
    }
}

static void write_file_str(const char *path, const char *content, unsigned mode)
{
    FILE *f = fopen(path, "wb");
    check(f != NULL, "open file for writing");
    fputs(content, f);
    fclose(f);
    chmod(path, mode);
}

static bool read_file_str(const char *path, char *out, size_t cap)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return false;
    size_t n = fread(out, 1, cap - 1, f);
    fclose(f);
    out[n] = '\0';
    return true;
}

static int run_cmd(const char *cmd)
{
    int rc = system(cmd);
    if (rc == -1)
        return -1;
    return WIFEXITED(rc) ? WEXITSTATUS(rc) : -1;
}

int main(int argc, char **argv)
{
    check(argc >= 2, "expected path to shimmy_pack_run executable as argv[1]");
    const char *packer = argv[1];

    char err[256] = {0};
    char tmp_root[512];
    snprintf(tmp_root, sizeof tmp_root, "/tmp/shimmy_run_test_%lu", (unsigned long)getpid());
    shimmy_desktop_uninstall(tmp_root, NULL, 0, true, NULL, 0);
    check(shimmy_desktop_mkdir_p(tmp_root, err, sizeof err), "create tmp root");

    char inst_bin[640];
    char game_bin[640];
    char payload_dir[640];
    char payload_sub[700];
    char payload_file[768];
    char run_file[640];
    char extract_dir[640];

    snprintf(inst_bin, sizeof inst_bin, "%s/demo_installer", tmp_root);
    snprintf(game_bin, sizeof game_bin, "%s/demo_game", tmp_root);
    snprintf(payload_dir, sizeof payload_dir, "%s/payload_src", tmp_root);
    snprintf(payload_sub, sizeof payload_sub, "%s/assets", payload_dir);
    snprintf(payload_file, sizeof payload_file, "%s/readme.txt", payload_sub);
    snprintf(run_file, sizeof run_file, "%s/demo-1.0.0.run", tmp_root);
    snprintf(extract_dir, sizeof extract_dir, "%s/extracted", tmp_root);

    check(shimmy_desktop_mkdir_p(payload_sub, err, sizeof err), "create payload sub dir");
    write_file_str(inst_bin, "#!/bin/sh\necho INSTALLER_RAN $SHIMMY_GAME_BIN\n", 0755);
    write_file_str(game_bin, "#!/bin/sh\necho CLEAN_GAME_BIN\n", 0755);
    write_file_str(payload_file, "SHIMMY_PAYLOAD_CONTENT_42\n", 0644);

    /* A compressible file the size of a small asset pack, so the gzip payload must beat the raw tar. */
    char big_file[768];
    snprintf(big_file, sizeof big_file, "%s/filler.txt", payload_sub);
    FILE *bf = fopen(big_file, "wb");
    check(bf != NULL, "open filler for writing");
    for (int i = 0; i < 20000; ++i)
        fprintf(bf, "line %d of the shimmy filler payload, repeated text compresses well\n", i % 700);
    fclose(bf);
    struct stat big_st;
    check(stat(big_file, &big_st) == 0, "stat filler");
    long raw_total = (long)big_st.st_size;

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
    snprintf(payload_cmd, sizeof payload_cmd,
             "n=$(sed -n 's/^SHIMMY_PAYLOAD_BYTES=//p' \"%s\") && tail -c \"$n\" \"%s\" | gzip -t", run_file, run_file);
    check(run_cmd(payload_cmd) == 0, "the embedded payload passes gzip -t");
    snprintf(payload_cmd, sizeof payload_cmd,
             "n=$(sed -n 's/^SHIMMY_PAYLOAD_BYTES=//p' \"%s\") && "
             "[ \"$(tail -c \"$n\" \"%s\" | head -c 10 | od -An -tx1 | tr -d ' \\n')\" = 1f8b0800000000000203 ]",
             run_file, run_file);
    check(run_cmd(payload_cmd) == 0, "the gzip header holds mtime 0 and OS 3");
    snprintf(payload_cmd, sizeof payload_cmd,
             "n=$(sed -n 's/^SHIMMY_PAYLOAD_BYTES=//p' \"%s\") && "
             "[ \"$(tail -c \"$n\" \"%s\" | gzip -dc | wc -c)\" -gt \"$((n * 4))\" ]",
             run_file, run_file);
    check(run_cmd(payload_cmd) == 0, "the inflated tar is much larger than the stored payload");

    /* The same inputs pack to the same bytes. */
    char run_again[700];
    snprintf(run_again, sizeof run_again, "%s/again.run", tmp_root);
    snprintf(cmd, sizeof cmd,
             "\"%s\" --output \"%s\" --installer \"%s\" --game-bin \"%s\" "
             "--payload \"%s\" --id demo --version 1.2.3 2>/dev/null && cmp -s \"%s\" \"%s\"",
             packer, run_again, inst_bin, game_bin, payload_dir, run_file, run_again);
    check(run_cmd(cmd) == 0, "packing twice yields identical bytes");

    /* Verify --check passes */
    snprintf(cmd, sizeof cmd, "\"%s\" --check >/dev/null", run_file);
    check(run_cmd(cmd) == 0, ".run --check passes integrity verification");

    /* Verify --extract roundtrip */
    snprintf(cmd, sizeof cmd, "\"%s\" --extract \"%s\"", run_file, extract_dir);
    check(run_cmd(cmd) == 0, ".run --extract succeeds");

    char extracted_inst[768];
    char extracted_game[768];
    char extracted_payload[768];
    char extracted_manifest[768];
    snprintf(extracted_inst, sizeof extracted_inst, "%s/installer/demo_installer", extract_dir);
    snprintf(extracted_game, sizeof extracted_game, "%s/game/demo_game", extract_dir);
    snprintf(extracted_payload, sizeof extracted_payload, "%s/payload/assets/readme.txt", extract_dir);
    snprintf(extracted_manifest, sizeof extracted_manifest, "%s/SHIMMY_MANIFEST", extract_dir);

    char buf[512];
    check(stat(extracted_inst, &st) == 0 && (st.st_mode & 0111) != 0, "extracted installer is executable");
    check(stat(extracted_game, &st) == 0 && (st.st_mode & 0111) != 0, "extracted game binary is executable");
    char installer_dir[768];
    snprintf(installer_dir, sizeof installer_dir, "%s/installer", extract_dir);
    int installer_entries = 0;
    DIR *dir = opendir(installer_dir);
    check(dir != NULL, "open the extracted installer folder");
    for (struct dirent *de = readdir(dir); de; de = readdir(dir))
        if (strcmp(de->d_name, ".") != 0 && strcmp(de->d_name, "..") != 0)
            installer_entries++;
    closedir(dir);
    check(installer_entries == 1, "the installer folder holds only the installer binary");
    check(read_file_str(extracted_payload, buf, sizeof buf) &&
          strcmp(buf, "SHIMMY_PAYLOAD_CONTENT_42\n") == 0,
          "extracted payload file matches byte-for-byte");
    char extracted_big[768];
    snprintf(extracted_big, sizeof extracted_big, "%s/payload/assets/filler.txt", extract_dir);
    snprintf(cmd, sizeof cmd, "cmp -s \"%s\" \"%s\"", big_file, extracted_big);
    check(run_cmd(cmd) == 0, "the large payload file round trips byte for byte");
    check(read_file_str(extracted_manifest, buf, sizeof buf) &&
          strstr(buf, "game_id=demo\n") != NULL &&
          strstr(buf, "version=1.2.3\n") != NULL &&
          strstr(buf, "game_bin=demo_game\n") != NULL,
          "SHIMMY_MANIFEST metadata intact");

    /* Verify default self-extracting execution invokes embedded installer with SHIMMY_GAME_BIN */
    snprintf(cmd, sizeof cmd, "\"%s\" | grep -q 'INSTALLER_RAN .*/game/demo_game'", run_file);
    check(run_cmd(cmd) == 0, ".run self-extraction launches embedded installer with clean game binary");

    /* Tamper with 1 byte in the embedded payload and confirm --check fails */
    FILE *tf = fopen(run_file, "r+b");
    check(tf != NULL, "open .run for tamper test");
    check(fseek(tf, -1500, SEEK_END) == 0, "seek into payload");
    int c = fgetc(tf);
    check(c != EOF, "read byte");
    check(fseek(tf, -1, SEEK_CUR) == 0, "seek back 1 byte");
    fputc((c ^ 0x55) & 0xFF, tf);
    fclose(tf);

    snprintf(cmd, sizeof cmd, "\"%s\" --check >/dev/null 2>&1", run_file);
    check(run_cmd(cmd) != 0, "tampered .run fails integrity check");

    shimmy_desktop_uninstall(tmp_root, NULL, 0, true, NULL, 0);
    puts("shimmy_run_bundle tests passed.");
    return 0;
}
