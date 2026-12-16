/* SPDX-License-Identifier: MIT */
/* Win32 window for the shared crash report and uninstall dialog. It matches the wizard: a GDI
 * painted brand sidebar and native controls on the light content pane. */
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

#include "shimmy/dialog.h"

#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>

#include "shimmy_win32_icon.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wctype.h>

#define DLG_W 860
#define DLG_H 560
#define SIDEBAR_W 250
#define FOOTER_H 68
#define IDC_BUTTON0 2001
#define IDC_CHOICE0 2101
#define IDC_BODY 2201
#define IDC_LINK_CAPTION 2301
#define IDC_LINK 2302
#define WM_SHIMMY_WORK_DONE (WM_APP + 11)

typedef struct {
    ShimmyDialogModel *m;
    ShimmyDialogHost host;
    HWND hwnd;
    HWND buttons[SHIMMY_DIALOG_MAX_BUTTONS];
    HWND choices[SHIMMY_DIALOG_MAX_CHOICES];
    HWND body;
    HWND link_caption;
    HWND link;
    HFONT font;
    HFONT font_title;
    HFONT font_mono;
    HFONT font_link;
    HBRUSH brush_content;
    HANDLE worker;
    char *shown_body;
    uint8_t icon[48 * 48 * 4]; /* The game icon scaled for the sidebar. */
    bool has_icon;
} Win32Dialog;

/* The plain crash dialog has no brand sidebar. */
static int sidebar_of(const Win32Dialog *d)
{
    return d->m->plain ? 0 : SIDEBAR_W;
}

static void to_wide(const char *src, wchar_t *dst, int cap)
{
    if (!src || MultiByteToWideChar(CP_UTF8, 0, src, -1, dst, cap) <= 0)
        dst[0] = L'\0';
}

/* The EDIT control wants CRLF line ends. Answers a heap string the caller frees. */
static wchar_t *body_to_wide(const char *text)
{
    if (!text)
        text = "";
    size_t lines = 1;
    for (const char *p = text; *p; ++p)
        lines += (*p == '\n');
    size_t len = strlen(text);
    char *crlf = (char *)malloc(len + lines + 1);
    if (!crlf)
        return NULL;
    size_t o = 0;
    for (const char *p = text; *p; ++p) {
        if (*p == '\n' && (p == text || p[-1] != '\r'))
            crlf[o++] = '\r';
        crlf[o++] = *p;
    }
    crlf[o] = '\0';
    int wn = MultiByteToWideChar(CP_UTF8, 0, crlf, -1, NULL, 0);
    wchar_t *w = wn > 0 ? (wchar_t *)malloc((size_t)wn * sizeof(wchar_t)) : NULL;
    if (w)
        MultiByteToWideChar(CP_UTF8, 0, crlf, -1, w, wn);
    free(crlf);
    return w;
}

static bool host_copy(ShimmyDialogHost *host, const char *text)
{
    Win32Dialog *d = (Win32Dialog *)host->ctx;
    int wn = MultiByteToWideChar(CP_UTF8, 0, text ? text : "", -1, NULL, 0);
    if (wn <= 0)
        return false;
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, (SIZE_T)wn * sizeof(wchar_t));
    if (!mem)
        return false;
    wchar_t *w = (wchar_t *)GlobalLock(mem);
    MultiByteToWideChar(CP_UTF8, 0, text ? text : "", -1, w, wn);
    GlobalUnlock(mem);
    if (!OpenClipboard(d->hwnd)) {
        GlobalFree(mem);
        return false;
    }
    EmptyClipboard();
    bool ok = SetClipboardData(CF_UNICODETEXT, mem) != NULL;
    CloseClipboard();
    if (!ok)
        GlobalFree(mem);
    return ok;
}

static bool shell_open(Win32Dialog *d, const char *target)
{
    wchar_t w[4096];
    to_wide(target, w, 4096);
    if (!w[0])
        return false;
    HINSTANCE r = ShellExecuteW(d->hwnd, L"open", w, NULL, NULL, SW_SHOWNORMAL);
    return (INT_PTR)r > 32;
}

static bool host_open_folder(ShimmyDialogHost *host, const char *path)
{
    return shell_open((Win32Dialog *)host->ctx, path);
}

static bool host_open_url(ShimmyDialogHost *host, const char *url)
{
    return shell_open((Win32Dialog *)host->ctx, url);
}

static int button_width(const char *label)
{
    int w = (int)strlen(label ? label : "") * 8 + 36;
    return w < 96 ? 96 : w;
}

static int summary_bottom(void)
{
    return 64 + 3 * 18 + 12;
}

static int text_width(HWND hwnd, HFONT font, const wchar_t *text)
{
    HDC hdc = GetDC(hwnd);
    HGDIOBJ old = SelectObject(hdc, font);
    SIZE sz = {0, 0};
    GetTextExtentPoint32W(hdc, text, (int)wcslen(text), &sz);
    SelectObject(hdc, old);
    ReleaseDC(hwnd, hdc);
    return sz.cx;
}

/* Places the footer link, left of the buttons, or hides it when the model has none. */
static void sync_link(Win32Dialog *d, int cx, int footer_y, int buttons_x)
{
    ShimmyDialogModel *m = d->m;
    if (!m->link_url || !m->link_url[0]) {
        ShowWindow(d->link_caption, SW_HIDE);
        ShowWindow(d->link, SW_HIDE);
        return;
    }
    int x = cx;
    if (m->link_caption && m->link_caption[0]) {
        char cap[96];
        snprintf(cap, sizeof cap, "%s:", m->link_caption);
        wchar_t wc[96];
        to_wide(cap, wc, 96);
        int cw = text_width(d->hwnd, d->font, wc);
        SetWindowTextW(d->link_caption, wc);
        MoveWindow(d->link_caption, x, footer_y + 7, cw + 2, 20, TRUE);
        ShowWindow(d->link_caption, SW_SHOW);
        x += cw + 8;
    } else {
        ShowWindow(d->link_caption, SW_HIDE);
    }
    wchar_t wl[512];
    to_wide(m->link_url, wl, 512);
    int lw = text_width(d->hwnd, d->font_link, wl);
    if (x + lw > buttons_x - 16)
        lw = buttons_x - 16 - x;
    SetWindowTextW(d->link, wl);
    MoveWindow(d->link, x, footer_y + 7, lw > 0 ? lw + 2 : 0, 20, TRUE);
    ShowWindow(d->link, lw > 0 ? SW_SHOW : SW_HIDE);
}

static void sync_controls(Win32Dialog *d)
{
    ShimmyDialogModel *m = d->m;
    RECT rc;
    GetClientRect(d->hwnd, &rc);
    int cx = sidebar_of(d) + 32;
    int cw = rc.right - sidebar_of(d) - 64;
    int y = summary_bottom() + 16;
    for (size_t i = 0; i < SHIMMY_DIALOG_MAX_CHOICES; ++i) {
        if (i < m->choice_count) {
            wchar_t w[256];
            to_wide(m->choices[i], w, 256);
            SetWindowTextW(d->choices[i], w);
            MoveWindow(d->choices[i], cx, y, cw, 26, TRUE);
            SendMessageW(d->choices[i], BM_SETCHECK, (int)i == m->choice ? BST_CHECKED : BST_UNCHECKED, 0);
            EnableWindow(d->choices[i], !m->busy);
            ShowWindow(d->choices[i], SW_SHOW);
            y += 30;
        } else {
            ShowWindow(d->choices[i], SW_HIDE);
        }
    }
    if (m->choice_count)
        y += 8;
    int status_y = rc.bottom - FOOTER_H - 26;
    if (m->body) {
        MoveWindow(d->body, cx, y, cw, status_y - 8 - y, TRUE);
        ShowWindow(d->body, SW_SHOW);
    } else {
        ShowWindow(d->body, SW_HIDE);
    }
    /* The body buffer can change in place, so the text is compared, never the pointer. Unchanged
     * text is left alone to keep the player's scroll position. */
    const char *body = m->body ? m->body : "";
    if (!d->shown_body || strcmp(d->shown_body, body) != 0) {
        wchar_t *wb = body_to_wide(body);
        if (wb) {
            SetWindowTextW(d->body, wb);
            free(wb);
        }
        free(d->shown_body);
        size_t n = strlen(body);
        d->shown_body = (char *)malloc(n + 1);
        if (d->shown_body)
            memcpy(d->shown_body, body, n + 1);
    }

    int total = 0;
    for (size_t i = 0; i < m->button_count; ++i)
        total += button_width(m->buttons[i].label) + (i ? 12 : 0);
    int bx = rc.right - 32 - total;
    sync_link(d, cx, rc.bottom - 52, bx);
    for (size_t i = 0; i < SHIMMY_DIALOG_MAX_BUTTONS; ++i) {
        if (i < m->button_count) {
            const ShimmyDialogButton *b = &m->buttons[i];
            wchar_t w[128];
            to_wide(b->label, w, 128);
            SetWindowTextW(d->buttons[i], w);
            int bw = button_width(b->label);
            MoveWindow(d->buttons[i], bx, rc.bottom - 52, bw, 34, TRUE);
            SendMessageW(d->buttons[i], BM_SETSTYLE, b->primary ? BS_DEFPUSHBUTTON : BS_PUSHBUTTON, TRUE);
            EnableWindow(d->buttons[i], b->enabled && !m->busy);
            ShowWindow(d->buttons[i], SW_SHOW);
            bx += bw + 12;
        } else {
            ShowWindow(d->buttons[i], SW_HIDE);
        }
    }
    InvalidateRect(d->hwnd, NULL, TRUE);
}

static void paint(Win32Dialog *d)
{
    ShimmyDialogModel *m = d->m;
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(d->hwnd, &ps);
    RECT rc;
    GetClientRect(d->hwnd, &rc);
    uint32_t accent_rgb = (m->desc && m->desc->accent_rgb) ? (m->desc->accent_rgb & 0xFFFFFFu) : 0x2563EBu;
    COLORREF accent = RGB((accent_rgb >> 16) & 0xFF, (accent_rgb >> 8) & 0xFF, accent_rgb & 0xFF);

    int side = sidebar_of(d);
    RECT content = {side, 0, rc.right, rc.bottom};
    FillRect(hdc, &content, d->brush_content);
    HBRUSH div = CreateSolidBrush(RGB(0xE2, 0xE8, 0xF0));
    RECT fdiv = {side, rc.bottom - FOOTER_H, rc.right, rc.bottom - FOOTER_H + 1};
    RECT hdiv = {side + 32, summary_bottom(), rc.right - 32, summary_bottom() + 1};
    FillRect(hdc, &fdiv, div);
    FillRect(hdc, &hdiv, div);
    SetBkMode(hdc, TRANSPARENT);

    if (side > 0) {
        RECT sb = {0, 0, side, rc.bottom};
        HBRUSH dark = CreateSolidBrush(RGB(0x14, 0x18, 0x21));
        FillRect(hdc, &sb, dark);
        DeleteObject(dark);
        HBRUSH acc = CreateSolidBrush(accent);
        RECT stripe = {0, 0, side, 6};
        FillRect(hdc, &stripe, acc);
        RECT vdiv = {side, 0, side + 1, rc.bottom};
        FillRect(hdc, &vdiv, div);

        const char *title = shimmy_display_title(m->desc);
        wchar_t wt[160];
        to_wide(title, wt, 160);
        if (d->has_icon) {
            shimmy_win32_paint_icon(hdc, 24, 28, 48, d->icon, RGB(0x14, 0x18, 0x21));
        } else {
            HGDIOBJ old_br = SelectObject(hdc, acc);
            HPEN pen = CreatePen(PS_SOLID, 1, accent);
            HGDIOBJ old_pen = SelectObject(hdc, pen);
            RoundRect(hdc, 24, 28, 72, 76, 12, 12);
            SelectObject(hdc, old_br);
            SelectObject(hdc, old_pen);
            DeleteObject(pen);
            SelectObject(hdc, d->font_title);
            SetTextColor(hdc, RGB(255, 255, 255));
            wchar_t mono[2] = {(wchar_t)towupper(wt[0] ? wt[0] : L'G'), L'\0'};
            RECT mono_r = {24, 34, 72, 72};
            DrawTextW(hdc, mono, 1, &mono_r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
        SelectObject(hdc, d->font_title);
        SetTextColor(hdc, RGB(255, 255, 255));
        RECT title_r = {24, 88, side - 16, 118};
        DrawTextW(hdc, wt, -1, &title_r, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);

        SelectObject(hdc, d->font);
        SetTextColor(hdc, RGB(0xCB, 0xD5, 0xE1));
        char ver[80];
        snprintf(ver, sizeof ver, "v%s", (m->desc && m->desc->version) ? m->desc->version : "0.0.0");
        wchar_t wv[80];
        to_wide(ver, wv, 80);
        RECT ver_r = {24, 124, side - 16, 146};
        DrawTextW(hdc, wv, -1, &ver_r, DT_LEFT | DT_SINGLELINE);
        if (m->caption[0]) {
            wchar_t wc[64];
            to_wide(m->caption, wc, 64);
            SetTextColor(hdc, RGB(255, 255, 255));
            RECT cap_r = {24, 176, side - 16, 200};
            DrawTextW(hdc, wc, -1, &cap_r, DT_LEFT | DT_SINGLELINE);
        }
        DeleteObject(acc);
    }
    DeleteObject(div);

    int cx = side + 32;
    wchar_t wh[160];
    to_wide(m->heading, wh, 160);
    SelectObject(hdc, d->font_title);
    SetTextColor(hdc, RGB(0x0F, 0x17, 0x2A));
    RECT head_r = {cx, 26, rc.right - 32, 58};
    DrawTextW(hdc, wh, -1, &head_r, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
    SelectObject(hdc, d->font);
    SetTextColor(hdc, RGB(0x47, 0x55, 0x69));
    wchar_t ws[512];
    to_wide(m->summary, ws, 512);
    RECT sum_r = {cx, 64, rc.right - 32, summary_bottom() - 4};
    DrawTextW(hdc, ws, -1, &sum_r, DT_LEFT | DT_WORDBREAK);
    if (m->status[0]) {
        wchar_t wst[256];
        to_wide(m->status, wst, 256);
        SetTextColor(hdc, m->status_is_error ? RGB(0xB9, 0x1C, 0x1C) : RGB(0x15, 0x80, 0x3D));
        RECT st_r = {cx, rc.bottom - FOOTER_H - 26, rc.right - 32, rc.bottom - FOOTER_H - 4};
        DrawTextW(hdc, wst, -1, &st_r, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
    }
    EndPaint(d->hwnd, &ps);
}

static DWORD WINAPI worker_main(LPVOID arg)
{
    Win32Dialog *d = (Win32Dialog *)arg;
    if (d->m->work)
        d->m->work(d->m);
    PostMessageW(d->hwnd, WM_SHIMMY_WORK_DONE, 0, 0);
    return 0;
}

static void press(Win32Dialog *d, size_t index)
{
    ShimmyDialogModel *m = d->m;
    if (m->busy || index >= m->button_count || !m->buttons[index].enabled)
        return;
    ShimmyDialogAfter after = m->on_button ? m->on_button(m, m->buttons[index].id, &d->host) : SHIMMY_DIALOG_CLOSE;
    if (after == SHIMMY_DIALOG_CLOSE) {
        DestroyWindow(d->hwnd);
        return;
    }
    if (after == SHIMMY_DIALOG_RUN_WORK && m->work) {
        m->busy = true;
        d->worker = CreateThread(NULL, 0, worker_main, d, 0, NULL);
        if (!d->worker) {
            m->work(m);
            m->busy = false;
            if (m->work_done)
                m->work_done(m);
        }
    }
    sync_controls(d);
}

static LRESULT CALLBACK dialog_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    Win32Dialog *d = (Win32Dialog *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
    case WM_CREATE: {
        CREATESTRUCTW *cs = (CREATESTRUCTW *)lp;
        d = (Win32Dialog *)cs->lpCreateParams;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)d);
        d->hwnd = hwnd;
        d->font = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                              CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
        d->font_title = CreateFontW(-22, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                                    CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
        d->font_mono = CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                                   CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, L"Consolas");
        d->brush_content = CreateSolidBrush(RGB(0xF8, 0xFA, 0xFC));
        d->has_icon = !d->m->plain && shimmy_brand_icon_rgba(d->m->desc, true, 48, d->icon);
        for (int i = 0; i < SHIMMY_DIALOG_MAX_BUTTONS; ++i) {
            d->buttons[i] = CreateWindowW(L"BUTTON", L"", WS_CHILD | WS_TABSTOP | BS_PUSHBUTTON, 0, 0, 10, 10, hwnd,
                                          (HMENU)(INT_PTR)(IDC_BUTTON0 + i), NULL, NULL);
            SendMessageW(d->buttons[i], WM_SETFONT, (WPARAM)d->font, TRUE);
        }
        for (int i = 0; i < SHIMMY_DIALOG_MAX_CHOICES; ++i) {
            d->choices[i] = CreateWindowW(L"BUTTON", L"", WS_CHILD | WS_TABSTOP | BS_AUTORADIOBUTTON | (i ? 0 : WS_GROUP),
                                          0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)(IDC_CHOICE0 + i), NULL, NULL);
            SendMessageW(d->choices[i], WM_SETFONT, (WPARAM)d->font, TRUE);
        }
        d->body = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                  WS_CHILD | WS_VSCROLL | WS_HSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL |
                                      ES_AUTOHSCROLL,
                                  0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IDC_BODY, NULL, NULL);
        SendMessageW(d->body, WM_SETFONT, (WPARAM)d->font_mono, TRUE);
        d->font_link = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, TRUE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                                   CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
        d->link_caption = CreateWindowW(L"STATIC", L"", WS_CHILD | SS_LEFT | SS_NOPREFIX, 0, 0, 10, 10, hwnd,
                                        (HMENU)(INT_PTR)IDC_LINK_CAPTION, NULL, NULL);
        SendMessageW(d->link_caption, WM_SETFONT, (WPARAM)d->font, TRUE);
        d->link = CreateWindowW(L"STATIC", L"", WS_CHILD | SS_LEFT | SS_NOPREFIX | SS_NOTIFY, 0, 0, 10, 10, hwnd,
                                (HMENU)(INT_PTR)IDC_LINK, NULL, NULL);
        SendMessageW(d->link, WM_SETFONT, (WPARAM)d->font_link, TRUE);
        sync_controls(d);
        return 0;
    }
    case WM_SETCURSOR:
        if (d && (HWND)wp == d->link) {
            SetCursor(LoadCursorW(NULL, IDC_HAND));
            return TRUE;
        }
        break;
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN:
        if (d && (HWND)lp != d->body) {
            SetBkMode((HDC)wp, TRANSPARENT);
            if ((HWND)lp == d->link)
                SetTextColor((HDC)wp, RGB((SHIMMY_LINK_RGB >> 16) & 0xFF, (SHIMMY_LINK_RGB >> 8) & 0xFF,
                                          SHIMMY_LINK_RGB & 0xFF));
            else if ((HWND)lp == d->link_caption)
                SetTextColor((HDC)wp, RGB(0x47, 0x55, 0x69));
            return (LRESULT)d->brush_content;
        }
        break;
    case WM_COMMAND:
        if (d) {
            int id = LOWORD(wp);
            if (id >= IDC_BUTTON0 && id < IDC_BUTTON0 + SHIMMY_DIALOG_MAX_BUTTONS) {
                press(d, (size_t)(id - IDC_BUTTON0));
            } else if (id == IDC_LINK && HIWORD(wp) == STN_CLICKED) {
                shimmy_dialog_open_link(d->m, &d->host);
                sync_controls(d);
            } else if (id >= IDC_CHOICE0 && id < IDC_CHOICE0 + SHIMMY_DIALOG_MAX_CHOICES && !d->m->busy) {
                int index = id - IDC_CHOICE0;
                if (index != d->m->choice) {
                    d->m->choice = index;
                    if (d->m->on_choice)
                        d->m->on_choice(d->m);
                    sync_controls(d);
                }
            }
            return 0;
        }
        break;
    case WM_SHIMMY_WORK_DONE:
        if (d) {
            if (d->worker) {
                WaitForSingleObject(d->worker, INFINITE);
                CloseHandle(d->worker);
                d->worker = NULL;
            }
            d->m->busy = false;
            if (d->m->work_done)
                d->m->work_done(d->m);
            sync_controls(d);
        }
        return 0;
    case WM_PAINT:
        if (d) {
            paint(d);
            return 0;
        }
        break;
    case WM_CLOSE:
        if (d && d->m->busy)
            return 0;
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        if (d) {
            DeleteObject(d->font);
            DeleteObject(d->font_title);
            DeleteObject(d->font_mono);
            DeleteObject(d->font_link);
            DeleteObject(d->brush_content);
        }
        PostQuitMessage(0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int shimmy_dialog_run(ShimmyDialogModel *m)
{
    if (!m)
        return 1;
    INITCOMMONCONTROLSEX icc;
    icc.dwSize = sizeof icc;
    icc.dwICC = ICC_STANDARD_CLASSES;
    InitCommonControlsEx(&icc);
    HINSTANCE hinst = GetModuleHandleW(NULL);
    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof wc);
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = dialog_wndproc;
    wc.hInstance = hinst;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = L"ShimmyDialogWindow";
    RegisterClassExW(&wc);

    Win32Dialog d;
    memset(&d, 0, sizeof d);
    d.m = m;
    d.host.copy_text = host_copy;
    d.host.open_folder = host_open_folder;
    d.host.open_url = host_open_url;
    d.host.ctx = &d;

    wchar_t title[160];
    to_wide(m->window_title[0] ? m->window_title : shimmy_display_title(m->desc), title, 160);
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT wr = {0, 0, DLG_W, DLG_H};
    AdjustWindowRect(&wr, style, FALSE);
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, title, style, CW_USEDEFAULT, CW_USEDEFAULT, wr.right - wr.left,
                                wr.bottom - wr.top, NULL, NULL, hinst, &d);
    if (!hwnd) {
        fprintf(stderr, "cannot create the dialog window\n");
        return 1;
    }
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);
    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (!IsDialogMessageW(hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    if (d.worker) {
        WaitForSingleObject(d.worker, INFINITE);
        CloseHandle(d.worker);
    }
    free(d.shown_body);
    return 0;
}

#endif
