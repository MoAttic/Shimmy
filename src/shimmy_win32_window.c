/* SPDX-License-Identifier: MIT */
/* The window, control and GDI helpers of the wizard and the dialog window. */
#if defined(_WIN32)

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include "shimmy_win32_window.h"
#include "shimmy_format.h"

#include <shellapi.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wctype.h>

const COLORREF SHIMMY_WIN32_PANE = RGB(0xF8, 0xFA, 0xFC);
const COLORREF SHIMMY_WIN32_DIVIDER = RGB(0xE2, 0xE8, 0xF0);
const COLORREF SHIMMY_WIN32_WHITE = RGB(0xFF, 0xFF, 0xFF);
const COLORREF SHIMMY_WIN32_HEADING = RGB(0x0F, 0x17, 0x2A);

static const COLORREF SIDEBAR_COLOR = RGB(0x14, 0x18, 0x21);
static const COLORREF VERSION_COLOR = RGB(0xCB, 0xD5, 0xE1);
static const COLORREF DEFAULT_ACCENT = RGB(0x25, 0x63, 0xEB);

/** The places of the brand sidebar in pixels. */
enum { STRIPE_H = 6, MARK_X = 24, MARK_Y = 28, MARK_CORNER = 12, LETTER_INSET_TOP = 6, LETTER_INSET_BOTTOM = 4 };

/** Buffer sizes in characters. */
enum { TITLE_CHARS = 160, LINE_CHARS = 2048, LETTER_CHARS = 4, TARGET_CHARS = 4096, VERSION_BYTES = 80 };

/** Where the channels of an 0xRRGGBB color sit, and the largest value of one. */
enum { RED_SHIFT = 16, GREEN_SHIFT = 8, CHANNEL_MAX = 255 };

/** The channels of a pixel. Red and blue change places between RGBA and BGRA. */
enum { FIRST = 0, GREEN = 1, THIRD = 2, ALPHA = 3 };

/** The first and the last of the UTF-16 units that start a surrogate pair. */
enum { PAIR_FIRST = 0xD800, PAIR_LAST = 0xDBFF };

/** ShellExecuteW answers more than this when it opened the target. */
enum { SHELL_FAILED_MAX = 32 };

/** The color depth of a painted bitmap. */
enum { BITMAP_BITS = 32 };

/** Tells whether a UTF-16 unit is the first half of a surrogate pair. */
static bool starts_pair(wchar_t unit)
{
    return unit >= PAIR_FIRST && unit <= PAIR_LAST;
}

/** Registers the window class unless an earlier window did. */
static bool register_class(const ShimmyWin32WindowSpec *spec)
{
    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof wc);
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = spec->proc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = spec->class_name;
    return RegisterClassExW(&wc) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
}

HWND shimmy_win32_open(const ShimmyWin32WindowSpec *spec)
{
    if (!register_class(spec)) {
        (void)fprintf(stderr, "cannot register the %s window\n", spec->name);
        return NULL;
    }
    wchar_t title[TITLE_CHARS];
    shimmy_win32_text(spec->title, title, TITLE_CHARS);
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT frame = {0, 0, spec->width, spec->height};
    AdjustWindowRect(&frame, style, FALSE);
    HWND hwnd = CreateWindowExW(0, spec->class_name, title, style, CW_USEDEFAULT, CW_USEDEFAULT,
                                frame.right - frame.left, frame.bottom - frame.top, NULL, NULL,
                                GetModuleHandleW(NULL), spec->param);
    if (!hwnd) {
        (void)fprintf(stderr, "cannot create the %s window\n", spec->name);
        return NULL;
    }
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);
    return hwnd;
}

void *shimmy_win32_adopt(HWND hwnd, LPARAM create)
{
    const CREATESTRUCTW *made = (const CREATESTRUCTW *)create;
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)made->lpCreateParams);
    return made->lpCreateParams;
}

HWND shimmy_win32_control(HWND parent, int id, const wchar_t *class_name, const wchar_t *text, DWORD style)
{
    DWORD edge = wcscmp(class_name, L"EDIT") == 0 ? WS_EX_CLIENTEDGE : 0;
    return CreateWindowExW(edge, class_name, text, WS_CHILD | style, 0, 0, 0, 0, parent, (HMENU)(INT_PTR)id, NULL,
                           NULL);
}

void shimmy_win32_place(HWND control, RECT box)
{
    MoveWindow(control, box.left, box.top, box.right - box.left, box.bottom - box.top, TRUE);
}

void shimmy_win32_show(HWND control, bool shown)
{
    ShowWindow(control, shown ? SW_SHOW : SW_HIDE);
}

void shimmy_win32_check(HWND control, bool checked)
{
    SendMessageW(control, BM_SETCHECK, checked ? BST_CHECKED : BST_UNCHECKED, 0);
}

void shimmy_win32_set_text(HWND control, const char *text)
{
    wchar_t wide[LINE_CHARS];
    shimmy_win32_text(text, wide, LINE_CHARS);
    SetWindowTextW(control, wide);
}

HFONT shimmy_win32_font(int height, int weight)
{
    return CreateFontW(-height, 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                       CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
}

void shimmy_win32_join(HANDLE *worker)
{
    if (!*worker) {
        return;
    }
    WaitForSingleObject(*worker, INFINITE);
    CloseHandle(*worker);
    *worker = NULL;
}

bool shimmy_win32_shell_open(HWND owner, const char *target)
{
    wchar_t wide[TARGET_CHARS];
    shimmy_win32_text(target, wide, TARGET_CHARS);
    if (!wide[0]) {
        return false;
    }
    HINSTANCE answer = ShellExecuteW(owner, L"open", wide, NULL, NULL, SW_SHOWNORMAL);
    return (INT_PTR)answer > SHELL_FAILED_MAX;
}

void shimmy_win32_text(const char *src, wchar_t *dst, int cap)
{
    dst[0] = L'\0';
    if (!src || !src[0]) {
        return;
    }
    int need = MultiByteToWideChar(CP_UTF8, 0, src, -1, NULL, 0);
    if (need <= cap) {
        if (need <= 0 || MultiByteToWideChar(CP_UTF8, 0, src, -1, dst, cap) <= 0) {
            dst[0] = L'\0';
        }
        return;
    }
    wchar_t *whole = (wchar_t *)malloc((size_t)need * sizeof *whole);
    if (!whole) {
        return;
    }
    if (MultiByteToWideChar(CP_UTF8, 0, src, -1, whole, need) > 0) {
        int keep = cap - 1;
        if (keep > 0 && starts_pair(whole[keep - 1])) {
            --keep; /* Never half of a surrogate pair. */
        }
        memcpy(dst, whole, (size_t)keep * sizeof *dst);
        dst[keep] = L'\0';
    }
    free(whole);
}

COLORREF shimmy_win32_accent(const ShimmyGameDescriptor *desc)
{
    if (!desc || !desc->accent_rgb) {
        return DEFAULT_ACCENT;
    }
    uint32_t rgb = desc->accent_rgb;
    return RGB((rgb >> RED_SHIFT) & CHANNEL_MAX, (rgb >> GREEN_SHIFT) & CHANNEL_MAX, rgb & CHANNEL_MAX);
}

void shimmy_win32_fill(HDC hdc, RECT box, COLORREF color)
{
    HBRUSH brush = CreateSolidBrush(color);
    FillRect(hdc, &box, brush);
    DeleteObject(brush);
}

/** The brush and pen of one shape, and what they replaced. */
typedef struct {
    HBRUSH brush;
    HPEN pen;
    HGDIOBJ old_brush;
    HGDIOBJ old_pen;
} ShapeTools;

/** Selects a brush and a one pixel pen. */
static ShapeTools take_tools(HDC hdc, COLORREF fill, COLORREF line)
{
    ShapeTools tools = {CreateSolidBrush(fill), CreatePen(PS_SOLID, 1, line), NULL, NULL};
    tools.old_brush = SelectObject(hdc, tools.brush);
    tools.old_pen = SelectObject(hdc, tools.pen);
    return tools;
}

/** Puts the earlier brush and pen back. */
static void drop_tools(HDC hdc, const ShapeTools *tools)
{
    SelectObject(hdc, tools->old_brush);
    SelectObject(hdc, tools->old_pen);
    DeleteObject(tools->brush);
    DeleteObject(tools->pen);
}

void shimmy_win32_dot(HDC hdc, RECT box, COLORREF color)
{
    ShapeTools tools = take_tools(hdc, color, color);
    Ellipse(hdc, box.left, box.top, box.right, box.bottom);
    drop_tools(hdc, &tools);
}

void shimmy_win32_round_box(HDC hdc, RECT box, int corner, COLORREF fill, COLORREF line)
{
    ShapeTools tools = take_tools(hdc, fill, line);
    RoundRect(hdc, box.left, box.top, box.right, box.bottom, corner, corner);
    drop_tools(hdc, &tools);
}

/** Draws UTF-16 text into a box. */
static void write_wide(HDC hdc, ShimmyWin32Ink ink, const wchar_t *text, RECT box)
{
    SelectObject(hdc, ink.font);
    SetTextColor(hdc, ink.color);
    SetBkMode(hdc, TRANSPARENT);
    DrawTextW(hdc, text, -1, &box, ink.format);
}

void shimmy_win32_write(HDC hdc, ShimmyWin32Ink ink, const char *text, RECT box)
{
    wchar_t wide[LINE_CHARS];
    shimmy_win32_text(text, wide, LINE_CHARS);
    write_wide(hdc, ink, wide, box);
}

/** Lays one channel over the color under it. */
static uint8_t over(unsigned channel, unsigned under, unsigned alpha)
{
    return (uint8_t)((channel * alpha + under * (CHANNEL_MAX - alpha)) / CHANNEL_MAX);
}

void shimmy_win32_blend(const uint8_t *rgba, size_t pixels, COLORREF under, uint8_t *bgra)
{
    for (size_t i = 0; i < pixels; ++i) {
        const uint8_t *from = rgba + i * SHIMMY_WIN32_PIXEL_BYTES;
        uint8_t *to = bgra + i * SHIMMY_WIN32_PIXEL_BYTES;
        to[FIRST] = over(from[THIRD], GetBValue(under), from[ALPHA]);
        to[GREEN] = over(from[GREEN], GetGValue(under), from[ALPHA]);
        to[THIRD] = over(from[FIRST], GetRValue(under), from[ALPHA]);
        to[ALPHA] = CHANNEL_MAX;
    }
}

void shimmy_win32_paint_bgra(HDC hdc, RECT box, const uint8_t *bgra)
{
    int width = box.right - box.left;
    int height = box.bottom - box.top;
    BITMAPINFO info;
    memset(&info, 0, sizeof info);
    info.bmiHeader.biSize = sizeof info.bmiHeader;
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height; /* The first row is the top one. */
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = BITMAP_BITS;
    info.bmiHeader.biCompression = BI_RGB;
    SetDIBitsToDevice(hdc, box.left, box.top, (DWORD)width, (DWORD)height, 0, 0, 0, (UINT)height, bgra, &info,
                      DIB_RGB_COLORS);
}

/** Draws the brand icon over the sidebar color. */
static void paint_icon(HDC hdc, const uint8_t *rgba, RECT box)
{
    uint8_t bgra[SHIMMY_WIN32_ICON_BYTES];
    shimmy_win32_blend(rgba, (size_t)SHIMMY_WIN32_ICON_SIZE * SHIMMY_WIN32_ICON_SIZE, SIDEBAR_COLOR, bgra);
    shimmy_win32_paint_bgra(hdc, box, bgra);
}

/** Draws an accent square with the first letter of the title. */
static void paint_letter(HDC hdc, const ShimmyWin32Brand *brand, RECT box)
{
    COLORREF accent = shimmy_win32_accent(brand->desc);
    shimmy_win32_round_box(hdc, box, MARK_CORNER, accent, accent);
    wchar_t letter[LETTER_CHARS];
    shimmy_win32_text(shimmy_display_title(brand->desc), letter, LETTER_CHARS);
    letter[0] = (wchar_t)towupper(letter[0]);
    letter[starts_pair(letter[0]) ? 2 : 1] = L'\0';
    ShimmyWin32Ink ink = {brand->font_title, SHIMMY_WIN32_WHITE, DT_CENTER | DT_VCENTER | DT_SINGLELINE};
    RECT inner = {box.left, box.top + LETTER_INSET_TOP, box.right, box.bottom - LETTER_INSET_BOTTOM};
    write_wide(hdc, ink, letter, inner);
}

void shimmy_win32_paint_brand(HDC hdc, const ShimmyWin32Brand *brand)
{
    shimmy_win32_fill(hdc, brand->area, SIDEBAR_COLOR);
    RECT stripe = {brand->area.left, brand->area.top, brand->area.right, brand->area.top + STRIPE_H};
    shimmy_win32_fill(hdc, stripe, shimmy_win32_accent(brand->desc));

    RECT mark = {MARK_X, MARK_Y, MARK_X + SHIMMY_WIN32_ICON_SIZE, MARK_Y + SHIMMY_WIN32_ICON_SIZE};
    if (brand->icon) {
        paint_icon(hdc, brand->icon, mark);
    } else {
        paint_letter(hdc, brand, mark);
    }

    ShimmyWin32Ink title = {brand->font_title, SHIMMY_WIN32_WHITE, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS};
    shimmy_win32_write(hdc, title, shimmy_display_title(brand->desc), brand->title);

    char version[VERSION_BYTES];
    bool named = brand->desc && brand->desc->version;
    shimmy_format_clip(version, sizeof version, "v%s", named ? brand->desc->version : "0.0.0");
    ShimmyWin32Ink small = {brand->font, VERSION_COLOR, DT_LEFT | DT_SINGLELINE};
    shimmy_win32_write(hdc, small, version, brand->version);
}

#endif
