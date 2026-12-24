/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_DESKTOP_H
#define SHIMMY_DESKTOP_H

#include "shimmy/shimmy.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Returns true if rel_path matches any entry in preserved_paths (exact or prefix match). */
bool shimmy_path_is_preserved(const char *rel_path,
                              const char *const *preserved_paths,
                              size_t preserved_count);

/* Returns true if an entry of preserved_paths lies somewhere under the folder rel_path. */
bool shimmy_path_holds_preserved(const char *rel_path,
                                 const char *const *preserved_paths,
                                 size_t preserved_count);

/* Reads version.txt from install_dir (or install_dir/<edition_key> when edition_key is set). */
bool shimmy_read_version_file(const char *install_dir,
                              const char *edition_key,
                              char *out_version,
                              size_t out_cap);

/* Writes version.txt into install_dir (or install_dir/<edition_key> when edition_key is set). */
bool shimmy_write_version_file(const char *install_dir,
                               const char *edition_key,
                               const char *version,
                               char *err,
                               size_t err_cap);

/* Resolves default writable user-data directory:
 * LOCALAPPDATA\<game_id> on Windows, XDG_DATA_HOME/<game_id> or HOME/.local/share/<game_id> on Linux. */
bool shimmy_desktop_user_data_dir(const char *game_id, char *out_path, size_t out_cap);

/* Resolves default user-writable install directory (zero UAC elevation required). */
bool shimmy_desktop_default_install_dir(const char *game_id, char *out_path, size_t out_cap);

/* Resolves the standalone clean game executable path inside install_dir. */
bool shimmy_desktop_clean_binary_path(const ShimmyGameDescriptor *desc,
                                      const char *install_dir,
                                      char *out_path,
                                      size_t out_cap);

/* Creates directories recursively. */
bool shimmy_desktop_mkdir_p(const char *path, char *err, size_t err_cap);

/* Copies staged files into target_dir while leaving existing preserved_paths untouched. */
bool shimmy_desktop_install_staged(const char *stage_dir,
                                   const char *target_dir,
                                   const char *const *preserved_paths,
                                   size_t preserved_count,
                                   char *err,
                                   size_t err_cap);

/* Installs stage_dir as pack edition_key under target_root/packs/<edition_key> and records it in
 * target_root/install-manifest.json (edition key, media_sha256, pack_schema_version and the files it
 * owns). The finished folder swaps in beside the old one, so a replaced pack leaves zero zombie
 * files and a failure keeps the earlier pack. Nothing outside packs/<edition_key> and the manifest
 * changes: user/ is never touched. A NULL or empty edition_key uses the default pack. */
bool shimmy_desktop_install_staged_pack(const char *stage_dir,
                                        const char *target_root,
                                        const char *edition_key,
                                        const char *media_sha256,
                                        uint32_t pack_schema_version,
                                        char *err,
                                        size_t err_cap);

/* Removes installed files under install_dir. Preserved user paths remain untouched
 * unless remove_user_data is explicitly true. */
bool shimmy_desktop_uninstall(const char *install_dir,
                              const char *const *preserved_paths,
                              size_t preserved_count,
                              bool remove_user_data,
                              char *err,
                              size_t err_cap);

/* Checks that a shortcut target names exactly one executable with zero arguments, flags or
 * field codes. exec_or_path is either:
 *  - a raw filesystem path. Spaces, apostrophes, ampersands, parentheses, backslashes and UTF-8
 *    are literal. A double quote, backtick, dollar sign, ';', '|', '<', '>' or a field code such
 *    as %f or %u is refused, as is " -" (a flag).
 *  - a Desktop Entry Exec value (the text after "Exec=" in a .desktop file) holding exactly one
 *    double quoted argument. String escapes (\\ \s) apply first, then the quoting rule
 *    (\" \` \$ \\), and a literal percent is %%. Nothing may follow the closing quote.
 * Control characters, '=', invalid UTF-8, leading or trailing spaces and empty paths are refused
 * in both forms. */
bool shimmy_desktop_validate_clean_exec(const char *exec_or_path, char *err, size_t err_cap);

/* Validates exec_or_path like shimmy_desktop_validate_clean_exec and writes the raw executable
 * path it names into out_path (quotes and escapes removed). */
bool shimmy_desktop_exec_to_path(const char *exec_or_path,
                                 char *out_path,
                                 size_t out_cap,
                                 char *err,
                                 size_t err_cap);

/* Validates exec_or_path and writes the Desktop Entry Exec value for it (the text after "Exec=").
 * A path with no reserved characters is written bare. Any other path is written as one double
 * quoted argument in the unambiguous file form: \\" \\` \\$ \\\\ and %%. */
bool shimmy_desktop_format_exec(const char *exec_or_path,
                                char *out,
                                size_t out_cap,
                                char *err,
                                size_t err_cap);

/* Writes a Linux .desktop entry with Exec naming exactly binary_path (raw path or one quoted
 * Exec argument) and zero arguments. Name, Path and Icon get the Desktop Entry string escapes. */
bool shimmy_desktop_write_linux_desktop_entry(const char *desktop_file_path,
                                              const ShimmyGameDescriptor *desc,
                                              const char *binary_path,
                                              const char *working_dir,
                                              const char *icon_name_or_path,
                                              char *err,
                                              size_t err_cap);

/* Writes a PNG icon into <xdg_data_home>/icons/hicolor/<size>x<size>/apps/<icon_name>.png. */
bool shimmy_desktop_write_hicolor_icon(const char *xdg_data_home,
                                       const char *icon_name,
                                       const uint8_t *png_bytes,
                                       size_t png_size,
                                       int size_px,
                                       char *out_path,
                                       size_t out_cap,
                                       char *err,
                                       size_t err_cap);

/* Answers whether path names a .png file, in any letter case. */
bool shimmy_desktop_path_is_png(const char *path);

/* Picks the IconLocation of a Windows .lnk. Explorer draws a blank page for a PNG path, so an
 * empty or .png icon_path answers binary_path with resource index 0. Any other icon_path is kept. */
const char *shimmy_desktop_windows_icon_location(const char *icon_path,
                                                 const char *binary_path,
                                                 int *out_index);

/* Copies path into out with every forward slash turned into a backslash, the form a Windows
 * .lnk IconLocation needs. Answers false when path is NULL or out is too small. */
bool shimmy_desktop_windows_backslashes(const char *path, char *out, size_t out_cap);

/* Writes a Windows .ico file holding one image that is the given PNG (Vista and later). */
bool shimmy_write_png_ico(const char *path,
                          const uint8_t *png_bytes,
                          size_t png_size,
                          char *err,
                          size_t err_cap);

/* Saves the shortcut icon of an install as <install_dir>/<id>.ico when windows_ico, else
 * <install_dir>/<id>.png. The image is the given PNG bytes.
 * Answers false with out_path empty when there is no image or the write fails. */
bool shimmy_desktop_save_shortcut_icon(const char *install_dir,
                                       const char *id,
                                       const uint8_t *png_bytes,
                                       size_t png_size,
                                       bool windows_ico,
                                       char *out_path,
                                       size_t out_cap,
                                       char *err,
                                       size_t err_cap);

/* Saves the icons of an install. <install_dir>/<id>.png is always written, the image the
 * uninstaller sidebar shows. When windows_ico, <install_dir>/<id>.ico is written beside it and
 * shortcut_path names the .ico, since a .lnk never points at a PNG. Otherwise shortcut_path names
 * the .png. Answers false with shortcut_path empty when there is no image or a write fails. */
bool shimmy_desktop_save_install_icons(const char *install_dir,
                                       const char *id,
                                       const uint8_t *png_bytes,
                                       size_t png_size,
                                       bool windows_ico,
                                       char *shortcut_path,
                                       size_t shortcut_cap,
                                       char *err,
                                       size_t err_cap);

#if defined(_WIN32)
/* Creates a Windows .lnk shortcut pointing to binary_path with empty Arguments. The icon is
 * icon_path, or binary_path resource 0 when icon_path is empty or a .png. */
bool shimmy_desktop_write_windows_lnk(const char *lnk_path,
                                      const char *binary_path,
                                      const char *working_dir,
                                      const char *icon_path,
                                      const char *description,
                                      char *err,
                                      size_t err_cap);
#endif

/* Registers argument-free Desktop and Application Menu shortcuts on the current desktop OS. */
bool shimmy_desktop_register_shortcuts(const ShimmyGameDescriptor *desc,
                                       const char *install_dir,
                                       const char *binary_path,
                                       const char *icon_path,
                                       bool create_desktop_shortcut,
                                       bool create_menu_shortcut,
                                       char *err,
                                       size_t err_cap);

/* Launches binary_path with zero command-line arguments and working_dir set. */
bool shimmy_desktop_launch_binary(const char *binary_path,
                                  const char *working_dir,
                                  char *err,
                                  size_t err_cap);

/* Writes an RGBA8888 pixel buffer to a valid PNG file (pure C11, zero external libs). */
bool shimmy_write_rgba_png(const char *path,
                           const uint8_t *rgba,
                           int width,
                           int height,
                           char *err,
                           size_t err_cap);

/* Checks if filename matches a semicolon-delimited filter like "*.z64;*.iso;*.zip". */
bool shimmy_match_media_filter(const char *filename, const char *media_filter);

#ifdef __cplusplus
}
#endif

#endif
