/* SPDX-License-Identifier: MIT */
#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "shimmy/desktop.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#define COBJMACROS
#include <windows.h>
#include <shlobj.h>
#include <objbase.h>
#include <shobjidl.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#endif

static void set_err(char *err, size_t err_cap, const char *msg)
{
    if (err && err_cap > 0)
        snprintf(err, err_cap, "%s", msg ? msg : "unknown error");
}

static void strip_trailing_seps(char *path)
{
    if (!path)
        return;
    size_t len = strlen(path);
    while (len > 1 && (path[len - 1] == '/' || path[len - 1] == '\\')) {
#if defined(_WIN32)
        if (len == 3 && path[1] == ':')
            break;
#endif
        path[--len] = '\0';
    }
}

static bool join_path(const char *base, const char *leaf, char *out, size_t out_cap)
{
    if (!base || !base[0] || !leaf || !leaf[0] || !out || out_cap == 0)
        return false;
    char clean_base[1024];
    snprintf(clean_base, sizeof clean_base, "%s", base);
    strip_trailing_seps(clean_base);
    while (*leaf == '/' || *leaf == '\\')
        ++leaf;
#if defined(_WIN32)
    const char sep = '\\';
#else
    const char sep = '/';
#endif
    int n = snprintf(out, out_cap, "%s%c%s", clean_base, sep, leaf);
    return n > 0 && (size_t)n < out_cap;
}

static void normalize_rel_path(const char *in, char *out, size_t out_cap)
{
    if (!out || out_cap == 0)
        return;
    out[0] = '\0';
    if (!in)
        return;
    size_t j = 0;
    size_t i = 0;
    while (in[i] == '/' || in[i] == '\\')
        ++i;
    while (in[i] == '.' && (in[i + 1] == '/' || in[i + 1] == '\\'))
        i += 2;
    while (in[i] && j + 1 < out_cap) {
        char c = in[i++];
        if (c == '\\')
            c = '/';
        if (c == '/' && j > 0 && out[j - 1] == '/')
            continue;
        out[j++] = c;
    }
    while (j > 0 && out[j - 1] == '/')
        --j;
    out[j] = '\0';
}

static int path_char_cmp(char a, char b)
{
#if defined(_WIN32)
    return tolower((unsigned char)a) - tolower((unsigned char)b);
#else
    return (unsigned char)a - (unsigned char)b;
#endif
}

static bool rel_path_matches_entry(const char *norm_rel, const char *norm_entry)
{
    if (!norm_entry[0])
        return false;
    size_t i = 0;
    while (norm_entry[i]) {
        if (!norm_rel[i] || path_char_cmp(norm_rel[i], norm_entry[i]) != 0)
            return false;
        ++i;
    }
    return norm_rel[i] == '\0' || norm_rel[i] == '/';
}

static bool rel_path_is_ancestor_of_entry(const char *norm_rel, const char *norm_entry)
{
    if (!norm_rel[0])
        return false;
    size_t i = 0;
    while (norm_rel[i]) {
        if (!norm_entry[i] || path_char_cmp(norm_rel[i], norm_entry[i]) != 0)
            return false;
        ++i;
    }
    return norm_entry[i] == '/';
}

bool shimmy_path_is_preserved(const char *rel_path,
                              const char *const *preserved_paths,
                              size_t preserved_count)
{
    if (!rel_path || !preserved_paths || preserved_count == 0)
        return false;
    char norm_rel[1024];
    normalize_rel_path(rel_path, norm_rel, sizeof norm_rel);
    if (!norm_rel[0])
        return false;
    for (size_t i = 0; i < preserved_count; ++i) {
        if (!preserved_paths[i])
            continue;
        char norm_entry[1024];
        normalize_rel_path(preserved_paths[i], norm_entry, sizeof norm_entry);
        if (rel_path_matches_entry(norm_rel, norm_entry))
            return true;
    }
    return false;
}

static bool path_holds_preserved_descendant(const char *rel_path,
                                            const char *const *preserved_paths,
                                            size_t preserved_count)
{
    if (!rel_path || !preserved_paths || preserved_count == 0)
        return false;
    char norm_rel[1024];
    normalize_rel_path(rel_path, norm_rel, sizeof norm_rel);
    if (!norm_rel[0])
        return false;
    for (size_t i = 0; i < preserved_count; ++i) {
        if (!preserved_paths[i])
            continue;
        char norm_entry[1024];
        normalize_rel_path(preserved_paths[i], norm_entry, sizeof norm_entry);
        if (rel_path_is_ancestor_of_entry(norm_rel, norm_entry))
            return true;
    }
    return false;
}

static bool build_version_path(const char *install_dir,
                               const char *edition_key,
                               char *out_path,
                               size_t out_cap)
{
    if (!install_dir || !install_dir[0] || !out_path || out_cap == 0)
        return false;
    if (edition_key && edition_key[0]) {
        char sub[1024];
        if (!join_path(install_dir, edition_key, sub, sizeof sub))
            return false;
        return join_path(sub, "version.txt", out_path, out_cap);
    }
    return join_path(install_dir, "version.txt", out_path, out_cap);
}

bool shimmy_read_version_file(const char *install_dir,
                              const char *edition_key,
                              char *out_version,
                              size_t out_cap)
{
    if (out_version && out_cap > 0)
        out_version[0] = '\0';
    if (!out_version || out_cap == 0)
        return false;
    char path[1024];
    if (!build_version_path(install_dir, edition_key, path, sizeof path))
        return false;
    FILE *f = fopen(path, "rb");
    if (!f)
        return false;
    char buf[256];
    size_t n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[n] = '\0';

    char *start = buf;
    while (*start && isspace((unsigned char)*start))
        ++start;
    char *end = start + strlen(start);
    while (end > start && isspace((unsigned char)end[-1]))
        *--end = '\0';
    if (!start[0])
        return false;
    snprintf(out_version, out_cap, "%s", start);
    return true;
}

bool shimmy_desktop_mkdir_p(const char *path, char *err, size_t err_cap)
{
    if (!path || !path[0]) {
        set_err(err, err_cap, "empty directory path");
        return false;
    }
    char tmp[1024];
    snprintf(tmp, sizeof tmp, "%s", path);
    strip_trailing_seps(tmp);

    size_t start = 0;
#if defined(_WIN32)
    if (isalpha((unsigned char)tmp[0]) && tmp[1] == ':')
        start = 2;
#endif
    for (size_t i = start + 1; tmp[i]; ++i) {
        if (tmp[i] == '/' || tmp[i] == '\\') {
            char saved = tmp[i];
            tmp[i] = '\0';
            if (tmp[0]) {
#if defined(_WIN32)
                CreateDirectoryA(tmp, NULL);
#else
                mkdir(tmp, 0755);
#endif
            }
            tmp[i] = saved;
        }
    }
#if defined(_WIN32)
    if (!CreateDirectoryA(tmp, NULL)) {
        DWORD attrs = GetFileAttributesA(tmp);
        if (attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_DIRECTORY)) {
            set_err(err, err_cap, "failed to create directory");
            return false;
        }
    }
#else
    if (mkdir(tmp, 0755) != 0 && errno != EEXIST) {
        set_err(err, err_cap, strerror(errno));
        return false;
    }
    struct stat st;
    if (stat(tmp, &st) != 0 || !S_ISDIR(st.st_mode)) {
        set_err(err, err_cap, "path exists and is not a directory");
        return false;
    }
#endif
    return true;
}

bool shimmy_write_version_file(const char *install_dir,
                               const char *edition_key,
                               const char *version,
                               char *err,
                               size_t err_cap)
{
    if (!install_dir || !install_dir[0] || !version || !version[0]) {
        set_err(err, err_cap, "invalid version file parameters");
        return false;
    }
    char dir[1024];
    if (edition_key && edition_key[0]) {
        if (!join_path(install_dir, edition_key, dir, sizeof dir)) {
            set_err(err, err_cap, "edition path too long");
            return false;
        }
    } else {
        snprintf(dir, sizeof dir, "%s", install_dir);
    }
    if (!shimmy_desktop_mkdir_p(dir, err, err_cap))
        return false;
    char path[1024];
    if (!join_path(dir, "version.txt", path, sizeof path)) {
        set_err(err, err_cap, "version.txt path too long");
        return false;
    }
    FILE *f = fopen(path, "wb");
    if (!f) {
        set_err(err, err_cap, "failed to open version.txt for writing");
        return false;
    }
    if (fprintf(f, "%s\n", version) < 0 || fclose(f) != 0) {
        set_err(err, err_cap, "failed to write version.txt");
        return false;
    }
    return true;
}

bool shimmy_desktop_user_data_dir(const char *game_id, char *out_path, size_t out_cap)
{
    if (!game_id || !game_id[0] || !out_path || out_cap == 0)
        return false;
#if defined(_WIN32)
    char base[1024];
    DWORD len = GetEnvironmentVariableA("LOCALAPPDATA", base, (DWORD)sizeof base);
    if (len == 0 || len >= sizeof base) {
        if (FAILED(SHGetFolderPathA(NULL, CSIDL_LOCAL_APPDATA, NULL, 0, base))) {
            len = GetEnvironmentVariableA("USERPROFILE", base, (DWORD)sizeof base);
            if (len == 0 || len >= sizeof base)
                return false;
            char appdata[1024];
            if (!join_path(base, "AppData\\Local", appdata, sizeof appdata))
                return false;
            snprintf(base, sizeof base, "%s", appdata);
        }
    }
    strip_trailing_seps(base);
    return join_path(base, game_id, out_path, out_cap);
#else
    const char *xdg = getenv("XDG_DATA_HOME");
    if (xdg && xdg[0]) {
        char base[1024];
        snprintf(base, sizeof base, "%s", xdg);
        strip_trailing_seps(base);
        return join_path(base, game_id, out_path, out_cap);
    }
    const char *home = getenv("HOME");
    if (!home || !home[0])
        return false;
    char local_share[1024];
    if (!join_path(home, ".local/share", local_share, sizeof local_share))
        return false;
    return join_path(local_share, game_id, out_path, out_cap);
#endif
}

bool shimmy_desktop_default_install_dir(const char *game_id, char *out_path, size_t out_cap)
{
    if (!game_id || !game_id[0] || !out_path || out_cap == 0)
        return false;
#if defined(_WIN32)
    char base[1024];
    DWORD len = GetEnvironmentVariableA("LOCALAPPDATA", base, (DWORD)sizeof base);
    if (len == 0 || len >= sizeof base) {
        if (FAILED(SHGetFolderPathA(NULL, CSIDL_LOCAL_APPDATA, NULL, 0, base)))
            return false;
    }
    strip_trailing_seps(base);
    char programs[1024];
    if (!join_path(base, "Programs", programs, sizeof programs))
        return false;
    return join_path(programs, game_id, out_path, out_cap);
#else
    return shimmy_desktop_user_data_dir(game_id, out_path, out_cap);
#endif
}

bool shimmy_desktop_clean_binary_path(const ShimmyGameDescriptor *desc,
                                      const char *install_dir,
                                      char *out_path,
                                      size_t out_cap)
{
    if (!desc || !install_dir || !install_dir[0] || !out_path || out_cap == 0)
        return false;
    const char *exe = (desc->executable_name && desc->executable_name[0]) ? desc->executable_name : desc->id;
    if (!exe || !exe[0])
        return false;
#if defined(_WIN32)
    char exe_name[256];
    size_t len = strlen(exe);
    if (len >= 4 &&
        tolower((unsigned char)exe[len - 4]) == '.' &&
        tolower((unsigned char)exe[len - 3]) == 'e' &&
        tolower((unsigned char)exe[len - 2]) == 'x' &&
        tolower((unsigned char)exe[len - 1]) == 'e') {
        snprintf(exe_name, sizeof exe_name, "%s", exe);
    } else {
        snprintf(exe_name, sizeof exe_name, "%s.exe", exe);
    }
    return join_path(install_dir, exe_name, out_path, out_cap);
#else
    return join_path(install_dir, exe, out_path, out_cap);
#endif
}

static bool path_exists(const char *path)
{
#if defined(_WIN32)
    return GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES;
#else
    struct stat st;
    return lstat(path, &st) == 0;
#endif
}

static bool copy_single_file(const char *src, const char *dst, char *err, size_t err_cap)
{
#if defined(_WIN32)
    if (!CopyFileA(src, dst, FALSE)) {
        set_err(err, err_cap, "failed to copy file");
        return false;
    }
    return true;
#else
    struct stat st;
    if (stat(src, &st) != 0) {
        set_err(err, err_cap, strerror(errno));
        return false;
    }
    FILE *in = fopen(src, "rb");
    if (!in) {
        set_err(err, err_cap, "failed to open staged source file");
        return false;
    }
    FILE *out = fopen(dst, "wb");
    if (!out) {
        fclose(in);
        set_err(err, err_cap, "failed to open destination file");
        return false;
    }
    uint8_t buf[16384];
    size_t n;
    bool ok = true;
    while ((n = fread(buf, 1, sizeof buf, in)) > 0) {
        if (fwrite(buf, 1, n, out) != n) {
            ok = false;
            break;
        }
    }
    if (ferror(in))
        ok = false;
    if (fclose(out) != 0)
        ok = false;
    fclose(in);
    if (!ok) {
        set_err(err, err_cap, "I/O error copying staged file");
        return false;
    }
    chmod(dst, st.st_mode & 0777);
    return true;
#endif
}

static bool copy_staged_recursive(const char *stage_root,
                                  const char *target_root,
                                  const char *rel_prefix,
                                  const char *const *preserved_paths,
                                  size_t preserved_count,
                                  char *err,
                                  size_t err_cap)
{
    char src_dir[1024];
    char dst_dir[1024];
    if (rel_prefix && rel_prefix[0]) {
        if (!join_path(stage_root, rel_prefix, src_dir, sizeof src_dir) ||
            !join_path(target_root, rel_prefix, dst_dir, sizeof dst_dir)) {
            set_err(err, err_cap, "path too long");
            return false;
        }
    } else {
        snprintf(src_dir, sizeof src_dir, "%s", stage_root);
        snprintf(dst_dir, sizeof dst_dir, "%s", target_root);
    }

    if (!shimmy_desktop_mkdir_p(dst_dir, err, err_cap))
        return false;

#if defined(_WIN32)
    char pattern[1024];
    if (!join_path(src_dir, "*", pattern, sizeof pattern)) {
        set_err(err, err_cap, "pattern path too long");
        return false;
    }
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE)
        return true;
    bool ok = true;
    do {
        if (strcmp(fd.cFileName, ".") == 0 || strcmp(fd.cFileName, "..") == 0)
            continue;
        char child_rel[1024];
        if (rel_prefix && rel_prefix[0])
            snprintf(child_rel, sizeof child_rel, "%s/%s", rel_prefix, fd.cFileName);
        else
            snprintf(child_rel, sizeof child_rel, "%s", fd.cFileName);

        char child_src[1024];
        char child_dst[1024];
        if (!join_path(src_dir, fd.cFileName, child_src, sizeof child_src) ||
            !join_path(dst_dir, fd.cFileName, child_dst, sizeof child_dst)) {
            set_err(err, err_cap, "child path too long");
            ok = false;
            break;
        }

        bool preserved = shimmy_path_is_preserved(child_rel, preserved_paths, preserved_count);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (!copy_staged_recursive(stage_root, target_root, child_rel,
                                       preserved_paths, preserved_count, err, err_cap)) {
                ok = false;
                break;
            }
        } else {
            if (preserved && path_exists(child_dst))
                continue;
            if (!copy_single_file(child_src, child_dst, err, err_cap)) {
                ok = false;
                break;
            }
        }
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    return ok;
#else
    DIR *d = opendir(src_dir);
    if (!d) {
        set_err(err, err_cap, strerror(errno));
        return false;
    }
    struct dirent *ent;
    bool ok = true;
    while ((ent = readdir(d)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0)
            continue;
        char child_rel[1024];
        if (rel_prefix && rel_prefix[0])
            snprintf(child_rel, sizeof child_rel, "%s/%s", rel_prefix, ent->d_name);
        else
            snprintf(child_rel, sizeof child_rel, "%s", ent->d_name);

        char child_src[1024];
        char child_dst[1024];
        if (!join_path(src_dir, ent->d_name, child_src, sizeof child_src) ||
            !join_path(dst_dir, ent->d_name, child_dst, sizeof child_dst)) {
            set_err(err, err_cap, "child path too long");
            ok = false;
            break;
        }
        struct stat st;
        if (lstat(child_src, &st) != 0) {
            set_err(err, err_cap, strerror(errno));
            ok = false;
            break;
        }
        bool preserved = shimmy_path_is_preserved(child_rel, preserved_paths, preserved_count);
        if (S_ISDIR(st.st_mode)) {
            if (!copy_staged_recursive(stage_root, target_root, child_rel,
                                       preserved_paths, preserved_count, err, err_cap)) {
                ok = false;
                break;
            }
        } else {
            if (preserved && path_exists(child_dst))
                continue;
            if (!copy_single_file(child_src, child_dst, err, err_cap)) {
                ok = false;
                break;
            }
        }
    }
    closedir(d);
    return ok;
#endif
}

bool shimmy_desktop_install_staged(const char *stage_dir,
                                   const char *target_dir,
                                   const char *const *preserved_paths,
                                   size_t preserved_count,
                                   char *err,
                                   size_t err_cap)
{
    if (!stage_dir || !stage_dir[0] || !target_dir || !target_dir[0]) {
        set_err(err, err_cap, "invalid stage or target directory");
        return false;
    }
    return copy_staged_recursive(stage_dir, target_dir, "", preserved_paths, preserved_count, err, err_cap);
}

static bool uninstall_recursive(const char *root_dir,
                                const char *rel_prefix,
                                const char *const *preserved_paths,
                                size_t preserved_count,
                                bool remove_user_data,
                                bool *out_kept_anything,
                                char *err,
                                size_t err_cap)
{
    char cur_dir[1024];
    if (rel_prefix && rel_prefix[0]) {
        if (!join_path(root_dir, rel_prefix, cur_dir, sizeof cur_dir)) {
            set_err(err, err_cap, "path too long");
            return false;
        }
    } else {
        snprintf(cur_dir, sizeof cur_dir, "%s", root_dir);
    }

    bool kept_here = false;

#if defined(_WIN32)
    char pattern[1024];
    if (!join_path(cur_dir, "*", pattern, sizeof pattern)) {
        set_err(err, err_cap, "path too long");
        return false;
    }
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (strcmp(fd.cFileName, ".") == 0 || strcmp(fd.cFileName, "..") == 0)
                continue;
            char child_rel[1024];
            if (rel_prefix && rel_prefix[0])
                snprintf(child_rel, sizeof child_rel, "%s/%s", rel_prefix, fd.cFileName);
            else
                snprintf(child_rel, sizeof child_rel, "%s", fd.cFileName);

            if (!remove_user_data && shimmy_path_is_preserved(child_rel, preserved_paths, preserved_count)) {
                kept_here = true;
                continue;
            }
            char child_path[1024];
            if (!join_path(cur_dir, fd.cFileName, child_path, sizeof child_path)) {
                FindClose(h);
                set_err(err, err_cap, "child path too long");
                return false;
            }
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                bool child_kept = false;
                if (!uninstall_recursive(root_dir, child_rel, preserved_paths, preserved_count,
                                         remove_user_data, &child_kept, err, err_cap)) {
                    FindClose(h);
                    return false;
                }
                if (child_kept || (!remove_user_data &&
                    path_holds_preserved_descendant(child_rel, preserved_paths, preserved_count))) {
                    kept_here = true;
                }
            } else {
                if (!DeleteFileA(child_path)) {
                    FindClose(h);
                    set_err(err, err_cap, "failed to delete file during uninstall");
                    return false;
                }
            }
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
    if (!kept_here)
        RemoveDirectoryA(cur_dir);
#else
    DIR *d = opendir(cur_dir);
    if (!d) {
        if (errno == ENOENT)
            return true;
        set_err(err, err_cap, strerror(errno));
        return false;
    }
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0)
            continue;
        char child_rel[1024];
        if (rel_prefix && rel_prefix[0])
            snprintf(child_rel, sizeof child_rel, "%s/%s", rel_prefix, ent->d_name);
        else
            snprintf(child_rel, sizeof child_rel, "%s", ent->d_name);

        if (!remove_user_data && shimmy_path_is_preserved(child_rel, preserved_paths, preserved_count)) {
            kept_here = true;
            continue;
        }
        char child_path[1024];
        if (!join_path(cur_dir, ent->d_name, child_path, sizeof child_path)) {
            closedir(d);
            set_err(err, err_cap, "child path too long");
            return false;
        }
        struct stat st;
        if (lstat(child_path, &st) != 0)
            continue;
        if (S_ISDIR(st.st_mode)) {
            bool child_kept = false;
            if (!uninstall_recursive(root_dir, child_rel, preserved_paths, preserved_count,
                                     remove_user_data, &child_kept, err, err_cap)) {
                closedir(d);
                return false;
            }
            if (child_kept || (!remove_user_data &&
                path_holds_preserved_descendant(child_rel, preserved_paths, preserved_count))) {
                kept_here = true;
            }
        } else {
            if (unlink(child_path) != 0) {
                closedir(d);
                set_err(err, err_cap, strerror(errno));
                return false;
            }
        }
    }
    closedir(d);
    if (!kept_here)
        rmdir(cur_dir);
#endif
    if (out_kept_anything)
        *out_kept_anything = kept_here;
    return true;
}

bool shimmy_desktop_uninstall(const char *install_dir,
                              const char *const *preserved_paths,
                              size_t preserved_count,
                              bool remove_user_data,
                              char *err,
                              size_t err_cap)
{
    if (!install_dir || !install_dir[0]) {
        set_err(err, err_cap, "invalid install directory");
        return false;
    }
    bool kept = false;
    return uninstall_recursive(install_dir, "", preserved_paths, preserved_count,
                               remove_user_data, &kept, err, err_cap);
}

bool shimmy_desktop_validate_clean_exec(const char *binary_path, char *err, size_t err_cap)
{
    if (!binary_path || !binary_path[0]) {
        set_err(err, err_cap, "binary path is empty");
        return false;
    }
    for (const char *p = binary_path; *p; ++p) {
        if (*p == '\n' || *p == '\r' || *p == '\t') {
            set_err(err, err_cap, "binary path contains control whitespace");
            return false;
        }
        /* Reject embedded command-line flags like " --user-dir" or " -flag". */
        if (*p == ' ' && p[1] == '-') {
            set_err(err, err_cap, "shortcut Exec must not include command-line arguments");
            return false;
        }
        if (*p == '"' || *p == '\'' || *p == ';' || *p == '|' || *p == '&' || *p == '`') {
            set_err(err, err_cap, "binary path contains shell metacharacters");
            return false;
        }
    }
    /* Reject Desktop Entry field codes (%f, %u, %F, etc.) in Exec. */
    if (strstr(binary_path, " %") != NULL) {
        set_err(err, err_cap, "shortcut Exec must not include field codes or arguments");
        return false;
    }
    return true;
}

bool shimmy_desktop_write_linux_desktop_entry(const char *desktop_file_path,
                                              const ShimmyGameDescriptor *desc,
                                              const char *binary_path,
                                              const char *working_dir,
                                              const char *icon_name_or_path,
                                              char *err,
                                              size_t err_cap)
{
    if (!desktop_file_path || !desktop_file_path[0] || !desc || !desc->title) {
        set_err(err, err_cap, "invalid desktop entry parameters");
        return false;
    }
    if (!shimmy_desktop_validate_clean_exec(binary_path, err, err_cap))
        return false;

    /* Ensure parent directory exists. */
    char parent[1024];
    snprintf(parent, sizeof parent, "%s", desktop_file_path);
    char *slash = strrchr(parent, '/');
    if (slash && slash != parent) {
        *slash = '\0';
        if (!shimmy_desktop_mkdir_p(parent, err, err_cap))
            return false;
    }

    FILE *f = fopen(desktop_file_path, "wb");
    if (!f) {
        set_err(err, err_cap, "failed to open .desktop file for writing");
        return false;
    }

    /* Quote Exec only if the binary path itself contains spaces (still zero flags). */
    bool has_space = strchr(binary_path, ' ') != NULL;
    fprintf(f, "[Desktop Entry]\n");
    fprintf(f, "Version=1.0\n");
    fprintf(f, "Type=Application\n");
    fprintf(f, "Name=%s\n", desc->title);
    if (has_space)
        fprintf(f, "Exec=\"%s\"\n", binary_path);
    else
        fprintf(f, "Exec=%s\n", binary_path);
    if (working_dir && working_dir[0])
        fprintf(f, "Path=%s\n", working_dir);
    if (icon_name_or_path && icon_name_or_path[0])
        fprintf(f, "Icon=%s\n", icon_name_or_path);
    else if (desc->id && desc->id[0])
        fprintf(f, "Icon=%s\n", desc->id);
    fprintf(f, "Terminal=false\n");
    fprintf(f, "Categories=Game;\n");

    if (fclose(f) != 0) {
        set_err(err, err_cap, "failed to flush .desktop file");
        return false;
    }
#if !defined(_WIN32)
    chmod(desktop_file_path, 0755);
#endif
    return true;
}

bool shimmy_desktop_write_hicolor_icon(const char *xdg_data_home,
                                       const char *icon_name,
                                       const uint8_t *png_bytes,
                                       size_t png_size,
                                       int size_px,
                                       char *out_path,
                                       size_t out_cap,
                                       char *err,
                                       size_t err_cap)
{
    if (!xdg_data_home || !xdg_data_home[0] || !icon_name || !icon_name[0] ||
        !png_bytes || png_size < 8 || size_px <= 0) {
        set_err(err, err_cap, "invalid hicolor icon parameters");
        return false;
    }
    char dir[1024];
    int dn = snprintf(dir, sizeof dir, "%s/icons/hicolor/%dx%d/apps", xdg_data_home, size_px, size_px);
    if (dn <= 0 || (size_t)dn >= sizeof dir) {
        set_err(err, err_cap, "icon directory path too long");
        return false;
    }
    if (!shimmy_desktop_mkdir_p(dir, err, err_cap))
        return false;

    char file_path[1024];
    int fn = snprintf(file_path, sizeof file_path, "%s/%s.png", dir, icon_name);
    if (fn <= 0 || (size_t)fn >= sizeof file_path) {
        set_err(err, err_cap, "icon file path too long");
        return false;
    }
    FILE *f = fopen(file_path, "wb");
    if (!f) {
        set_err(err, err_cap, "failed to open hicolor icon file");
        return false;
    }
    bool ok = fwrite(png_bytes, 1, png_size, f) == png_size;
    if (fclose(f) != 0)
        ok = false;
    if (!ok) {
        set_err(err, err_cap, "failed to write hicolor icon file");
        return false;
    }
    if (out_path && out_cap > 0)
        snprintf(out_path, out_cap, "%s", file_path);
    return true;
}

#if defined(_WIN32)
static bool utf8_to_wide(const char *src, wchar_t *dst, int dst_cap)
{
    if (!src || !dst || dst_cap <= 0)
        return false;
    int n = MultiByteToWideChar(CP_UTF8, 0, src, -1, dst, dst_cap);
    return n > 0;
}

bool shimmy_desktop_write_windows_lnk(const char *lnk_path,
                                      const char *binary_path,
                                      const char *working_dir,
                                      const char *icon_path,
                                      const char *description,
                                      char *err,
                                      size_t err_cap)
{
    if (!lnk_path || !lnk_path[0]) {
        set_err(err, err_cap, "invalid shortcut path");
        return false;
    }
    if (!shimmy_desktop_validate_clean_exec(binary_path, err, err_cap))
        return false;

    wchar_t w_lnk[MAX_PATH];
    wchar_t w_bin[MAX_PATH];
    wchar_t w_dir[MAX_PATH];
    wchar_t w_ico[MAX_PATH];
    wchar_t w_desc[256];

    if (!utf8_to_wide(lnk_path, w_lnk, MAX_PATH) ||
        !utf8_to_wide(binary_path, w_bin, MAX_PATH)) {
        set_err(err, err_cap, "UTF-8 conversion failed");
        return false;
    }
    w_dir[0] = L'\0';
    w_ico[0] = L'\0';
    w_desc[0] = L'\0';
    if (working_dir && working_dir[0])
        utf8_to_wide(working_dir, w_dir, MAX_PATH);
    if (icon_path && icon_path[0])
        utf8_to_wide(icon_path, w_ico, MAX_PATH);
    if (description && description[0])
        utf8_to_wide(description, w_desc, 256);

    HRESULT hr_init = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    bool should_uninit = (hr_init == S_OK || hr_init == S_FALSE);

    IShellLinkW *link = NULL;
    HRESULT hr = CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER,
                                  &IID_IShellLinkW, (void **)&link);
    if (FAILED(hr) || !link) {
        if (should_uninit)
            CoUninitialize();
        set_err(err, err_cap, "failed to create IShellLinkW");
        return false;
    }

    IShellLinkW_SetPath(link, w_bin);
    IShellLinkW_SetArguments(link, L"");
    if (w_dir[0])
        IShellLinkW_SetWorkingDirectory(link, w_dir);
    if (w_ico[0])
        IShellLinkW_SetIconLocation(link, w_ico, 0);
    if (w_desc[0])
        IShellLinkW_SetDescription(link, w_desc);

    IPersistFile *pf = NULL;
    hr = IShellLinkW_QueryInterface(link, &IID_IPersistFile, (void **)&pf);
    bool ok = false;
    if (SUCCEEDED(hr) && pf) {
        ok = SUCCEEDED(IPersistFile_Save(pf, w_lnk, TRUE));
        IPersistFile_Release(pf);
    }
    IShellLinkW_Release(link);
    if (should_uninit)
        CoUninitialize();

    if (!ok) {
        set_err(err, err_cap, "failed to save Windows .lnk shortcut");
        return false;
    }
    return true;
}
#endif

bool shimmy_desktop_register_shortcuts(const ShimmyGameDescriptor *desc,
                                       const char *install_dir,
                                       const char *binary_path,
                                       const char *icon_path,
                                       bool create_desktop_shortcut,
                                       bool create_menu_shortcut,
                                       char *err,
                                       size_t err_cap)
{
    if (!desc || !desc->id || !desc->title) {
        set_err(err, err_cap, "invalid game descriptor");
        return false;
    }
    if (!create_desktop_shortcut && !create_menu_shortcut)
        return true;
    if (!shimmy_desktop_validate_clean_exec(binary_path, err, err_cap))
        return false;

#if defined(_WIN32)
    char folder[MAX_PATH];
    char lnk_path[1024];
    char lnk_name[256];
    snprintf(lnk_name, sizeof lnk_name, "%s.lnk", desc->title);

    if (create_desktop_shortcut) {
        if (SUCCEEDED(SHGetFolderPathA(NULL, CSIDL_DESKTOPDIRECTORY, NULL, 0, folder))) {
            if (join_path(folder, lnk_name, lnk_path, sizeof lnk_path)) {
                if (!shimmy_desktop_write_windows_lnk(lnk_path, binary_path, install_dir,
                                                      icon_path, desc->title, err, err_cap))
                    return false;
            }
        }
    }
    if (create_menu_shortcut) {
        if (SUCCEEDED(SHGetFolderPathA(NULL, CSIDL_PROGRAMS, NULL, 0, folder))) {
            if (join_path(folder, lnk_name, lnk_path, sizeof lnk_path)) {
                if (!shimmy_desktop_write_windows_lnk(lnk_path, binary_path, install_dir,
                                                      icon_path, desc->title, err, err_cap))
                    return false;
            }
        }
    }
    return true;
#else
    char xdg_base[1024];
    const char *xdg = getenv("XDG_DATA_HOME");
    const char *home = getenv("HOME");
    if (xdg && xdg[0]) {
        snprintf(xdg_base, sizeof xdg_base, "%s", xdg);
        strip_trailing_seps(xdg_base);
    } else if (home && home[0]) {
        if (!join_path(home, ".local/share", xdg_base, sizeof xdg_base)) {
            set_err(err, err_cap, "XDG_DATA_HOME path too long");
            return false;
        }
    } else {
        set_err(err, err_cap, "cannot resolve HOME or XDG_DATA_HOME");
        return false;
    }

    const char *icon_ref = (icon_path && icon_path[0]) ? icon_path : desc->id;
    if (desc->game_icon_png && desc->game_icon_png_size >= 8 && (!icon_path || !icon_path[0])) {
        char written_icon[1024];
        if (shimmy_desktop_write_hicolor_icon(xdg_base, desc->id,
                                              desc->game_icon_png, desc->game_icon_png_size,
                                              256, written_icon, sizeof written_icon, err, err_cap)) {
            icon_ref = desc->id;
        }
    }

    char desktop_file[1024];
    if (create_menu_shortcut) {
        int n = snprintf(desktop_file, sizeof desktop_file, "%s/applications/%s.desktop", xdg_base, desc->id);
        if (n <= 0 || (size_t)n >= sizeof desktop_file) {
            set_err(err, err_cap, "application menu shortcut path too long");
            return false;
        }
        if (!shimmy_desktop_write_linux_desktop_entry(desktop_file, desc, binary_path,
                                                      install_dir, icon_ref, err, err_cap))
            return false;
    }
    if (create_desktop_shortcut && home && home[0]) {
        int n = snprintf(desktop_file, sizeof desktop_file, "%s/Desktop/%s.desktop", home, desc->id);
        if (n > 0 && (size_t)n < sizeof desktop_file) {
            char desktop_dir[1024];
            if (join_path(home, "Desktop", desktop_dir, sizeof desktop_dir) && path_exists(desktop_dir)) {
                if (!shimmy_desktop_write_linux_desktop_entry(desktop_file, desc, binary_path,
                                                              install_dir, icon_ref, err, err_cap))
                    return false;
            }
        }
    }
    return true;
#endif
}

bool shimmy_desktop_launch_binary(const char *binary_path,
                                  const char *working_dir,
                                  char *err,
                                  size_t err_cap)
{
    if (!shimmy_desktop_validate_clean_exec(binary_path, err, err_cap))
        return false;
#if defined(_WIN32)
    wchar_t w_bin[MAX_PATH];
    wchar_t w_dir[MAX_PATH];
    if (!utf8_to_wide(binary_path, w_bin, MAX_PATH)) {
        set_err(err, err_cap, "UTF-8 conversion failed");
        return false;
    }
    const wchar_t *dir_ptr = NULL;
    if (working_dir && working_dir[0] && utf8_to_wide(working_dir, w_dir, MAX_PATH))
        dir_ptr = w_dir;

    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof si);
    memset(&pi, 0, sizeof pi);
    si.cb = sizeof si;
    if (!CreateProcessW(w_bin, NULL, NULL, NULL, FALSE, 0, NULL, dir_ptr, &si, &pi)) {
        set_err(err, err_cap, "failed to launch game binary");
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
#else
    pid_t pid = fork();
    if (pid < 0) {
        set_err(err, err_cap, strerror(errno));
        return false;
    }
    if (pid == 0) {
        if (working_dir && working_dir[0]) {
            if (chdir(working_dir) != 0)
                _exit(127);
        }
        char *argv[2];
        argv[0] = (char *)binary_path;
        argv[1] = NULL;
        execv(binary_path, argv);
        _exit(127);
    }
    return true;
#endif
}

/* --- Minimal pure-C11 uncompressed RGBA PNG writer (zero external libs) --- */

static uint32_t png_adler32(const uint8_t *data, size_t len)
{
    uint32_t a = 1u;
    uint32_t b = 0u;
    for (size_t i = 0; i < len; ++i) {
        a = (a + data[i]) % 65521u;
        b = (b + a) % 65521u;
    }
    return (b << 16) | a;
}

static void put_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)((v >> 24) & 0xFFu);
    p[1] = (uint8_t)((v >> 16) & 0xFFu);
    p[2] = (uint8_t)((v >> 8) & 0xFFu);
    p[3] = (uint8_t)(v & 0xFFu);
}

static bool write_png_chunk(FILE *f, const char type[4], const uint8_t *data, size_t len)
{
    uint8_t hdr[8];
    put_be32(hdr, (uint32_t)len);
    memcpy(hdr + 4, type, 4);
    if (fwrite(hdr, 1, 8, f) != 8)
        return false;
    if (len > 0 && fwrite(data, 1, len, f) != len)
        return false;

    uint32_t crc = 0xFFFFFFFFu;
    for (int i = 0; i < 4; ++i) {
        crc ^= (uint8_t)type[i];
        for (int b = 0; b < 8; ++b)
            crc = (crc & 1u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
    }
    for (size_t i = 0; i < len; ++i) {
        crc ^= data[i];
        for (int b = 0; b < 8; ++b)
            crc = (crc & 1u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
    }
    crc ^= 0xFFFFFFFFu;

    uint8_t crc_buf[4];
    put_be32(crc_buf, crc);
    return fwrite(crc_buf, 1, 4, f) == 4;
}

bool shimmy_write_rgba_png(const char *path,
                           const uint8_t *rgba,
                           int width,
                           int height,
                           char *err,
                           size_t err_cap)
{
    if (!path || !rgba || width <= 0 || height <= 0) {
        set_err(err, err_cap, "invalid PNG image parameters");
        return false;
    }
    size_t row_bytes = (size_t)width * 4u + 1u;
    size_t raw_size = row_bytes * (size_t)height;
    uint8_t *raw = (uint8_t *)malloc(raw_size);
    if (!raw) {
        set_err(err, err_cap, "out of memory encoding PNG");
        return false;
    }
    for (int y = 0; y < height; ++y) {
        uint8_t *dst = raw + (size_t)y * row_bytes;
        dst[0] = 0; /* Filter type None */
        memcpy(dst + 1, rgba + (size_t)y * (size_t)width * 4u, (size_t)width * 4u);
    }

    size_t block_count = (raw_size + 65534u) / 65535u;
    if (block_count == 0)
        block_count = 1;
    size_t zlib_size = 2u + raw_size + block_count * 5u + 4u;
    uint8_t *zbuf = (uint8_t *)malloc(zlib_size);
    if (!zbuf) {
        free(raw);
        set_err(err, err_cap, "out of memory encoding PNG zlib stream");
        return false;
    }

    size_t pos = 0;
    zbuf[pos++] = 0x78; /* zlib CMF: deflate 32K window */
    zbuf[pos++] = 0x01; /* zlib FLG: no dict, check bits */

    size_t offset = 0;
    while (offset < raw_size) {
        size_t chunk = raw_size - offset;
        if (chunk > 65535u)
            chunk = 65535u;
        bool last = (offset + chunk >= raw_size);
        zbuf[pos++] = last ? 0x01 : 0x00;
        uint16_t len16 = (uint16_t)chunk;
        uint16_t nlen16 = (uint16_t)(~len16);
        zbuf[pos++] = (uint8_t)(len16 & 0xFFu);
        zbuf[pos++] = (uint8_t)((len16 >> 8) & 0xFFu);
        zbuf[pos++] = (uint8_t)(nlen16 & 0xFFu);
        zbuf[pos++] = (uint8_t)((nlen16 >> 8) & 0xFFu);
        memcpy(zbuf + pos, raw + offset, chunk);
        pos += chunk;
        offset += chunk;
    }
    put_be32(zbuf + pos, png_adler32(raw, raw_size));
    pos += 4;
    free(raw);

    FILE *f = fopen(path, "wb");
    if (!f) {
        free(zbuf);
        set_err(err, err_cap, "failed to open PNG output file");
        return false;
    }
    static const uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    uint8_t ihdr[13];
    put_be32(ihdr, (uint32_t)width);
    put_be32(ihdr + 4, (uint32_t)height);
    ihdr[8] = 8;  /* bit depth */
    ihdr[9] = 6;  /* RGBA */
    ihdr[10] = 0; /* compression */
    ihdr[11] = 0; /* filter */
    ihdr[12] = 0; /* interlace */

    bool ok = fwrite(sig, 1, 8, f) == 8 &&
              write_png_chunk(f, "IHDR", ihdr, sizeof ihdr) &&
              write_png_chunk(f, "IDAT", zbuf, pos) &&
              write_png_chunk(f, "IEND", NULL, 0);
    if (fclose(f) != 0)
        ok = false;
    free(zbuf);
    if (!ok) {
        set_err(err, err_cap, "failed writing PNG file");
        return false;
    }
    return true;
}

static bool wildcard_match_ci(const char *pattern, const char *str)
{
    while (*pattern) {
        if (*pattern == '*') {
            while (*pattern == '*')
                ++pattern;
            if (!*pattern)
                return true;
            while (*str) {
                if (wildcard_match_ci(pattern, str))
                    return true;
                ++str;
            }
            return false;
        }
        if (!*str)
            return false;
        if (*pattern != '?' && tolower((unsigned char)*pattern) != tolower((unsigned char)*str))
            return false;
        ++pattern;
        ++str;
    }
    return *str == '\0';
}

bool shimmy_match_media_filter(const char *filename, const char *media_filter)
{
    if (!filename || !filename[0])
        return false;
    if (!media_filter || !media_filter[0])
        return true;

    const char *base = filename;
    for (const char *p = filename; *p; ++p) {
        if (*p == '/' || *p == '\\')
            base = p + 1;
    }

    const char *p = media_filter;
    while (*p) {
        while (*p == ';' || *p == ' ')
            ++p;
        if (!*p)
            break;
        char pat[128];
        size_t i = 0;
        while (*p && *p != ';') {
            if (i + 1 < sizeof pat)
                pat[i++] = *p;
            ++p;
        }
        while (i > 0 && pat[i - 1] == ' ')
            --i;
        pat[i] = '\0';
        if (pat[0] && wildcard_match_ci(pat, base))
            return true;
    }
    return false;
}
