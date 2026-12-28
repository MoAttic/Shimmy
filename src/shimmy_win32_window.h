/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_WIN32_WINDOW_H
#define SHIMMY_WIN32_WINDOW_H

/* What the wizard and the dialog window share on Windows: the window itself, its controls, UTF-8
 * text, GDI shapes and the brand sidebar. */

#include "shimmy/shimmy.h"

#include <windows.h>

#include <stdbool.h>
#include <stdint.h>

/** The brand icon is drawn at this size, with this many bytes for each pixel. */
enum { SHIMMY_WIN32_ICON_SIZE = 48, SHIMMY_WIN32_PIXEL_BYTES = 4 };

/** The bytes of one brand icon in RGBA8888. */
enum { SHIMMY_WIN32_ICON_BYTES = SHIMMY_WIN32_ICON_SIZE * SHIMMY_WIN32_ICON_SIZE * SHIMMY_WIN32_PIXEL_BYTES };

/** The colors both windows use. */
extern const COLORREF SHIMMY_WIN32_PANE;
extern const COLORREF SHIMMY_WIN32_DIVIDER;
extern const COLORREF SHIMMY_WIN32_WHITE;
extern const COLORREF SHIMMY_WIN32_HEADING;

/** What shimmy_win32_open needs to make a fixed size window. */
typedef struct {
    const wchar_t *class_name;
    WNDPROC proc;
    const char *title; /* UTF-8 */
    const char *name;  /* Names the window in an error, such as "wizard". */
    int width;         /* Client area in pixels. */
    int height;
    void *param; /* The lpCreateParams of WM_CREATE. */
} ShimmyWin32WindowSpec;

/** Registers the class, then creates and shows the window. Answers NULL with the cause on stderr. */
HWND shimmy_win32_open(const ShimmyWin32WindowSpec *spec);

/** Takes the pointer that shimmy_win32_open passed to WM_CREATE and keeps it with the window. */
void *shimmy_win32_adopt(HWND hwnd, LPARAM create);

/** Creates a control of a window. The style gets WS_CHILD added. The text is UTF-16. */
HWND shimmy_win32_control(HWND parent, int id, const wchar_t *class_name, const wchar_t *text, DWORD style);

/** Moves a control to a box in client pixels. */
void shimmy_win32_place(HWND control, RECT box);

/** Shows or hides a control. */
void shimmy_win32_show(HWND control, bool shown);

/** Sets or clears the mark of a checkbox or a radio button. */
void shimmy_win32_check(HWND control, bool checked);

/** Sets the text of a control from UTF-8. */
void shimmy_win32_set_text(HWND control, const char *text);

/** Creates a Segoe UI font. The height is in pixels and the weight one of FW_NORMAL and FW_SEMIBOLD. */
HFONT shimmy_win32_font(int height, int weight);

/** Waits for a worker thread, closes it and clears the handle. Does nothing for NULL. */
void shimmy_win32_join(HANDLE *worker);

/** Asks the shell to open a link or a folder. */
bool shimmy_win32_shell_open(HWND owner, const char *target);

/** Writes src as UTF-16 for display. Text longer than dst is cut and always ends with a zero, which
 * MultiByteToWideChar alone does not promise. */
void shimmy_win32_text(const char *src, wchar_t *dst, int cap);

/** Answers a descriptor's accent color, or the blue of the kit. */
COLORREF shimmy_win32_accent(const ShimmyGameDescriptor *desc);

/** Fills a box with one color. */
void shimmy_win32_fill(HDC hdc, RECT box, COLORREF color);

/** Fills an ellipse with one color. */
void shimmy_win32_dot(HDC hdc, RECT box, COLORREF color);

/** Fills a box with rounded corners and draws its outline. */
void shimmy_win32_round_box(HDC hdc, RECT box, int corner, COLORREF fill, COLORREF line);

/** How a text is drawn: its font, its color and the DT_ flags of DrawTextW. */
typedef struct {
    HFONT font;
    COLORREF color;
    UINT format;
} ShimmyWin32Ink;

/** Draws UTF-8 text into a box. */
void shimmy_win32_write(HDC hdc, ShimmyWin32Ink ink, const char *text, RECT box);

/** Blends RGBA pixels over a color into the BGRA bytes that shimmy_win32_paint_bgra takes. */
void shimmy_win32_blend(const uint8_t *rgba, size_t pixels, COLORREF under, uint8_t *bgra);

/** Paints BGRA pixels 1:1 into a box of their own size. */
void shimmy_win32_paint_bgra(HDC hdc, RECT box, const uint8_t *bgra);

/** What the brand sidebar shows. */
typedef struct {
    const ShimmyGameDescriptor *desc;
    const uint8_t *icon; /* SHIMMY_WIN32_ICON_BYTES of RGBA, or NULL for the first letter of the title. */
    HFONT font;
    HFONT font_title;
    RECT area;
    RECT title;
    RECT version;
} ShimmyWin32Brand;

/** Draws the dark sidebar with its accent stripe, the brand icon, the title and the version. */
void shimmy_win32_paint_brand(HDC hdc, const ShimmyWin32Brand *brand);

#endif
