/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_WIN32_BADGE_H
#define SHIMMY_WIN32_BADGE_H

/* The clickable Ko-fi support badge as a Win32 child control. It paints the embedded badge PNG
 * 1:1, shows the hand cursor, darkens while the pointer is over it or it has focus, and sends
 * WM_COMMAND with BN_CLICKED to its parent on a click, Enter or Space. Include after windows.h
 * and shimmy/render.h. */

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define SHIMMY_WIN32_BADGE_CLASS L"ShimmySupportBadge"

typedef struct {
    bool hovered;
    bool pressed;
    bool ready[2];
    uint8_t bgra[2][SHIMMY_SUPPORT_BADGE_W * SHIMMY_SUPPORT_BADGE_H * 4]; /* Normal, then hovered. */
} ShimmyWin32Badge;

/* Decodes one state of the badge and blends it over bg into BGRA for SetDIBitsToDevice. */
static bool shimmy_win32_badge_prepare(ShimmyWin32Badge *b, int k, COLORREF bg)
{
    uint8_t rgba[SHIMMY_SUPPORT_BADGE_W * SHIMMY_SUPPORT_BADGE_H * 4];
    if (!shimmy_support_badge_rgba(k == 1, rgba))
        return false;
    unsigned br = GetRValue(bg), bgc = GetGValue(bg), bb = GetBValue(bg);
    for (int i = 0; i < SHIMMY_SUPPORT_BADGE_W * SHIMMY_SUPPORT_BADGE_H; ++i) {
        const uint8_t *p = rgba + (size_t)i * 4u;
        unsigned a = p[3];
        b->bgra[k][i * 4 + 0] = (uint8_t)((p[2] * a + bb * (255u - a)) / 255u);
        b->bgra[k][i * 4 + 1] = (uint8_t)((p[1] * a + bgc * (255u - a)) / 255u);
        b->bgra[k][i * 4 + 2] = (uint8_t)((p[0] * a + br * (255u - a)) / 255u);
        b->bgra[k][i * 4 + 3] = 255;
    }
    b->ready[k] = true;
    return true;
}

static void shimmy_win32_badge_click(HWND hwnd)
{
    HWND parent = GetParent(hwnd);
    if (parent)
        SendMessageW(parent, WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(hwnd), BN_CLICKED), (LPARAM)hwnd);
}

static LRESULT CALLBACK shimmy_win32_badge_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    ShimmyWin32Badge *b = (ShimmyWin32Badge *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
    case WM_NCCREATE:
        b = (ShimmyWin32Badge *)calloc(1, sizeof *b);
        if (!b)
            return FALSE;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)b);
        break;
    case WM_NCDESTROY:
        free(b);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        break;
    case WM_SETCURSOR:
        SetCursor(LoadCursorW(NULL, IDC_HAND));
        return TRUE;
    case WM_MOUSEMOVE:
        if (b && !b->hovered) {
            b->hovered = true;
            TRACKMOUSEEVENT tme;
            memset(&tme, 0, sizeof tme);
            tme.cbSize = sizeof tme;
            tme.dwFlags = TME_LEAVE;
            tme.hwndTrack = hwnd;
            TrackMouseEvent(&tme);
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    case WM_MOUSELEAVE:
        if (b) {
            b->hovered = false;
            b->pressed = false;
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    case WM_LBUTTONDOWN:
        if (b) {
            b->pressed = true;
            SetFocus(hwnd);
        }
        return 0;
    case WM_LBUTTONUP:
        if (b && b->pressed) {
            b->pressed = false;
            shimmy_win32_badge_click(hwnd);
        }
        return 0;
    case WM_GETDLGCODE: {
        const MSG *km = (const MSG *)lp;
        if (km && km->message == WM_KEYDOWN && (km->wParam == VK_RETURN || km->wParam == VK_SPACE))
            return DLGC_WANTMESSAGE;
        return 0;
    }
    case WM_KEYDOWN:
        if (wp == VK_RETURN || wp == VK_SPACE) {
            shimmy_win32_badge_click(hwnd);
            return 0;
        }
        break;
    case WM_SETFOCUS:
    case WM_KILLFOCUS:
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        if (b) {
            bool focused = GetFocus() == hwnd;
            int k = (b->hovered || focused) ? 1 : 0;
            if (b->ready[k] || shimmy_win32_badge_prepare(b, k, RGB(0xF8, 0xFA, 0xFC))) {
                BITMAPINFO bi;
                memset(&bi, 0, sizeof bi);
                bi.bmiHeader.biSize = sizeof bi.bmiHeader;
                bi.bmiHeader.biWidth = SHIMMY_SUPPORT_BADGE_W;
                bi.bmiHeader.biHeight = -SHIMMY_SUPPORT_BADGE_H;
                bi.bmiHeader.biPlanes = 1;
                bi.bmiHeader.biBitCount = 32;
                bi.bmiHeader.biCompression = BI_RGB;
                SetDIBitsToDevice(hdc, 0, 0, SHIMMY_SUPPORT_BADGE_W, SHIMMY_SUPPORT_BADGE_H, 0, 0, 0,
                                  SHIMMY_SUPPORT_BADGE_H, b->bgra[k], &bi, DIB_RGB_COLORS);
            }
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

/* Creates the hidden badge control at x, y under parent. The window text is its accessible name. */
static HWND shimmy_win32_badge_create(HWND parent, int id, int x, int y)
{
    HINSTANCE hinst = GetModuleHandleW(NULL);
    WNDCLASSEXW known;
    memset(&known, 0, sizeof known);
    known.cbSize = sizeof known;
    if (!GetClassInfoExW(hinst, SHIMMY_WIN32_BADGE_CLASS, &known)) {
        WNDCLASSEXW wc;
        memset(&wc, 0, sizeof wc);
        wc.cbSize = sizeof wc;
        wc.lpfnWndProc = shimmy_win32_badge_proc;
        wc.hInstance = hinst;
        wc.hCursor = LoadCursorW(NULL, IDC_HAND);
        wc.lpszClassName = SHIMMY_WIN32_BADGE_CLASS;
        RegisterClassExW(&wc);
    }
    return CreateWindowExW(0, SHIMMY_WIN32_BADGE_CLASS, L"" SHIMMY_SUPPORT_BADGE_LABEL, WS_CHILD | WS_TABSTOP, x, y,
                           SHIMMY_SUPPORT_BADGE_W, SHIMMY_SUPPORT_BADGE_H, parent, (HMENU)(INT_PTR)id, hinst, NULL);
}

#endif
