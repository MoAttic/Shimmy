/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_PORTAL_H
#define SHIMMY_PORTAL_H

/* xdg-desktop-portal FileChooser client. libdbus-1 is opened with dlopen at run time,
 * so the core binary links no D-Bus library and still runs where no session bus exists. */

#include <stdbool.h>
#include <stddef.h>

typedef enum {
    SHIMMY_PORTAL_CHOSEN = 0,
    SHIMMY_PORTAL_CANCELLED = 1,
    SHIMMY_PORTAL_UNAVAILABLE = 2
} ShimmyPortalResult;

typedef struct {
    const char *parent_window; /* "wayland:<handle>", "x11:<xid>" or "" */
    const char *title;
    bool folder;
    const char *current_folder; /* Absolute directory or NULL */
    const char *filter_label;   /* e.g. "ROM files" */
    const char *filter;         /* Semicolon list like "*.z64;*.iso", NULL for none */
} ShimmyPortalRequest;

/* Shows the portal file chooser and blocks this thread until the user answers.
 * UNAVAILABLE names the cause in err so the caller can fall back to the in-app picker. */
ShimmyPortalResult shimmy_portal_pick(const ShimmyPortalRequest *req,
                                      char *out_path,
                                      size_t out_cap,
                                      char *err,
                                      size_t err_cap);

/* Asks the portal OpenURI interface to open a web link (OpenURI) or show a local folder
 * (OpenDirectory). Answers CHOSEN when the portal accepted the request and UNAVAILABLE with the
 * cause in err when no portal answered, so the caller can fall back to xdg-open. */
ShimmyPortalResult shimmy_portal_open(const char *parent_window,
                                      const char *uri_or_folder,
                                      bool folder,
                                      char *err,
                                      size_t err_cap);

/* Decodes a file:// URI into a local path. False for other schemes or bad escapes. */
bool shimmy_portal_uri_to_path(const char *uri, char *out_path, size_t out_cap);

/* Builds the portal request object path for a sender unique name and token. */
bool shimmy_portal_request_path(const char *unique_name,
                                const char *token,
                                char *out,
                                size_t out_cap);

#endif
