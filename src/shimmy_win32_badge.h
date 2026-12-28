/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_WIN32_BADGE_H
#define SHIMMY_WIN32_BADGE_H

/* The clickable Ko-fi support badge as a Win32 child control. It paints the embedded badge PNG
 * 1:1, shows the hand cursor, darkens while the pointer is over it or it has focus, and sends
 * WM_COMMAND with BN_CLICKED to its parent on a click, Enter or Space. */

#include <windows.h>

/** Creates the hidden badge control at x, y under parent. The window text is its accessible name. */
HWND shimmy_win32_badge_create(HWND parent, int id, int x, int y);

#endif
