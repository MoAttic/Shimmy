/* SPDX-License-Identifier: MIT */
/* The support badge control. */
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

#include "shimmy_win32_badge.h"

#include "shimmy/render.h"
#include "shimmy_win32_window.h"

#include <stdlib.h>
#include <string.h>

static const wchar_t BADGE_CLASS[] = L"ShimmySupportBadge";

/** The pixels and bytes of one badge image. */
enum {
    BADGE_PIXELS = SHIMMY_SUPPORT_BADGE_W * SHIMMY_SUPPORT_BADGE_H,
    BADGE_BYTES = BADGE_PIXELS * SHIMMY_WIN32_PIXEL_BYTES
};

/** The two looks of the badge. */
enum { LOOK_PLAIN, LOOK_LIT, LOOK_COUNT };

/** The state of one badge control. */
typedef struct {
    bool hovered;
    bool pressed;
    bool ready[LOOK_COUNT];
    uint8_t bgra[LOOK_COUNT][BADGE_BYTES];
} Badge;

/** Decodes one look of the badge over the pane color. A look that is ready stays as it is. */
static bool prepare(Badge *badge, int look)
{
    if (!badge->ready[look]) {
        uint8_t rgba[BADGE_BYTES];
        if (!shimmy_support_badge_rgba(look == LOOK_LIT, rgba)) {
            return false;
        }
        shimmy_win32_blend(rgba, BADGE_PIXELS, SHIMMY_WIN32_PANE, badge->bgra[look]);
        badge->ready[look] = true;
    }
    return true;
}

/** Tells the parent that the badge was clicked. */
static void click(HWND hwnd)
{
    HWND parent = GetParent(hwnd);
    if (parent) {
        SendMessageW(parent, WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(hwnd), BN_CLICKED), (LPARAM)hwnd);
    }
}

/** Tells whether a key presses the badge. */
static bool presses(WPARAM key)
{
    return key == VK_RETURN || key == VK_SPACE;
}

/** Lights the badge when the pointer comes in and asks to hear when it leaves. */
static void on_mouse_move(HWND hwnd, Badge *badge)
{
    if (badge->hovered) {
        return;
    }
    badge->hovered = true;
    TRACKMOUSEEVENT track;
    memset(&track, 0, sizeof track);
    track.cbSize = sizeof track;
    track.dwFlags = TME_LEAVE;
    track.hwndTrack = hwnd;
    TrackMouseEvent(&track);
    InvalidateRect(hwnd, NULL, FALSE);
}

/** Ends a press. It is a click when it began on the badge. */
static void on_button_up(HWND hwnd, Badge *badge)
{
    if (badge->pressed) {
        badge->pressed = false;
        click(hwnd);
    }
}

/** Keeps Enter and Space from the dialog manager, so they reach the badge. */
static LRESULT on_dialog_code(LPARAM lp)
{
    const MSG *key = (const MSG *)lp;
    bool wanted = key && key->message == WM_KEYDOWN && presses(key->wParam);
    return wanted ? DLGC_WANTMESSAGE : 0;
}

/** Paints the badge in its current look. */
static void on_paint(HWND hwnd, Badge *badge)
{
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hwnd, &ps);
    int look = badge->hovered || GetFocus() == hwnd ? LOOK_LIT : LOOK_PLAIN;
    if (prepare(badge, look)) {
        RECT box = {0, 0, SHIMMY_SUPPORT_BADGE_W, SHIMMY_SUPPORT_BADGE_H};
        shimmy_win32_paint_bgra(hdc, box, badge->bgra[look]);
    }
    EndPaint(hwnd, &ps);
}

/** Handles what the pointer does. Answers false for any other message. */
static bool on_pointer(HWND hwnd, Badge *badge, UINT msg)
{
    switch (msg) {
    case WM_MOUSEMOVE:
        on_mouse_move(hwnd, badge);
        return true;
    case WM_MOUSELEAVE:
        badge->hovered = false;
        badge->pressed = false;
        InvalidateRect(hwnd, NULL, FALSE);
        return true;
    case WM_LBUTTONDOWN:
        badge->pressed = true;
        SetFocus(hwnd);
        return true;
    case WM_LBUTTONUP:
        on_button_up(hwnd, badge);
        return true;
    default:
        return false;
    }
}

/** Handles a message of a badge that has its state. */
static LRESULT on_message(HWND hwnd, Badge *badge, UINT msg, WPARAM wp, LPARAM lp)
{
    if (on_pointer(hwnd, badge, msg)) {
        return 0;
    }
    switch (msg) {
    case WM_SETCURSOR:
        SetCursor(LoadCursorW(NULL, IDC_HAND));
        return TRUE;
    case WM_GETDLGCODE:
        return on_dialog_code(lp);
    case WM_KEYDOWN:
        if (presses(wp)) {
            click(hwnd);
            return 0;
        }
        break;
    case WM_SETFOCUS:
    case WM_KILLFOCUS:
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        on_paint(hwnd, badge);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

/** The window procedure. It makes the state of the badge and frees it. */
static LRESULT CALLBACK badge_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_NCCREATE) {
        Badge *made = (Badge *)calloc(1, sizeof *made);
        if (!made) {
            return FALSE;
        }
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)made);
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    Badge *badge = (Badge *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (!badge) {
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    if (msg == WM_NCDESTROY) {
        free(badge);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    return on_message(hwnd, badge, msg, wp, lp);
}

/** Registers the badge class once. */
static void register_badge(HINSTANCE instance)
{
    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof wc);
    wc.cbSize = sizeof wc;
    if (GetClassInfoExW(instance, BADGE_CLASS, &wc)) {
        return;
    }
    memset(&wc, 0, sizeof wc);
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = badge_proc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(NULL, IDC_HAND);
    wc.lpszClassName = BADGE_CLASS;
    RegisterClassExW(&wc);
}

HWND shimmy_win32_badge_create(HWND parent, int id, int x, int y)
{
    HINSTANCE instance = GetModuleHandleW(NULL);
    register_badge(instance);
    return CreateWindowExW(0, BADGE_CLASS, L"" SHIMMY_SUPPORT_BADGE_LABEL, WS_CHILD | WS_TABSTOP, x, y,
                           SHIMMY_SUPPORT_BADGE_W, SHIMMY_SUPPORT_BADGE_H, parent, (HMENU)(INT_PTR)id, instance, NULL);
}

#endif
