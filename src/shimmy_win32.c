/* SPDX-License-Identifier: MIT */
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

#include "shimmy/shimmy.h"
#include "shimmy/desktop.h"
#include "shimmy/render.h"
#include "shimmy/wizard.h"

#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>

#include "shimmy_win32_icon.h"

#include <ctype.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wctype.h>

#define WIN_W 860
#define WIN_H 560
#define SIDEBAR_W 250

#define IDC_BTN_CANCEL 1001
#define IDC_BTN_BACK 1002
#define IDC_BTN_NEXT 1003
#define IDC_EDIT_MEDIA 1004
#define IDC_BTN_BROWSE_MEDIA 1005
#define IDC_EDIT_DIR 1006
#define IDC_BTN_BROWSE_DIR 1007
#define IDC_CHK_DESKTOP 1008
#define IDC_CHK_MENU 1009
#define IDC_CHK_LAUNCH 1010
#define IDC_PROGRESS_BAR 1011
#define IDC_SUPPORT_CAPTION 1012
#define IDC_SUPPORT_LINK 1013
#define IDC_LIST_MEDIA 1014
#define IDC_BTN_CLEAR_MEDIA 1015
#define IDC_CHK_PORTABLE 1016

/* Support panel on the Finish screen, under the launch checkbox. */
#define SUPPORT_PANEL_Y 252
#define SUPPORT_PANEL_H 66

/* Multi-media list box on Select Media. The status line sits under it. */
#define MEDIA_LIST_Y 140
#define MEDIA_LIST_H 132

#define WM_SHIMMY_PROGRESS (WM_APP + 1)
#define WM_SHIMMY_DONE (WM_APP + 2)

typedef struct {
    ShimmyWizardState state;
    HWND hwnd;
    HFONT font_regular;
    HFONT font_bold;
    HFONT font_title;
    HFONT font_link;
    HBRUSH brush_content;
    HBRUSH brush_card;

    HWND btn_cancel;
    HWND btn_back;
    HWND btn_next;
    HWND edit_media;
    HWND btn_browse_media;
    HWND list_media;      /* Multi-media list of validated items. */
    HWND btn_clear_media; /* Multi-media Clear. */
    HWND edit_dir;
    HWND btn_browse_dir;
    HWND chk_desktop;
    HWND chk_menu;
    HWND chk_portable;
    HWND chk_launch;
    HWND progress_bar;
    HWND support_caption;
    HWND support_link;
    uint8_t icon[48 * 48 * 4]; /* The descriptor icon scaled for the sidebar. */
    bool has_icon;

    HANDLE worker_thread;
    bool worker_active;
    bool launch_after_close;
} Win32Wizard;

static COLORREF rgb_to_colorref(uint32_t rgb)
{
    return RGB((rgb >> 16) & 0xFFu, (rgb >> 8) & 0xFFu, rgb & 0xFFu);
}

static void utf8_to_wide_buf(const char *src, wchar_t *dst, int cap)
{
    if (!dst || cap <= 0)
        return;
    dst[0] = L'\0';
    if (!src || !src[0])
        return;
    MultiByteToWideChar(CP_UTF8, 0, src, -1, dst, cap);
}

static void wide_to_utf8_buf(const wchar_t *src, char *dst, int cap)
{
    if (!dst || cap <= 0)
        return;
    dst[0] = '\0';
    if (!src || !src[0])
        return;
    WideCharToMultiByte(CP_UTF8, 0, src, -1, dst, cap, NULL, NULL);
}

static void win32_progress_cb(int percent, const char *stage, void *userdata)
{
    Win32Wizard *w = (Win32Wizard *)userdata;
    (void)stage;
    if (w && w->hwnd)
        PostMessageW(w->hwnd, WM_SHIMMY_PROGRESS, (WPARAM)percent, 0);
}

static DWORD WINAPI win32_install_thread(LPVOID param)
{
    Win32Wizard *w = (Win32Wizard *)param;
    shimmy_wizard_execute_install(&w->state, win32_progress_cb, w);
    PostMessageW(w->hwnd, WM_SHIMMY_DONE, 0, 0);
    return 0;
}

static bool win32_open_url(const char *url, void *ctx)
{
    Win32Wizard *w = (Win32Wizard *)ctx;
    wchar_t wurl[1024];
    utf8_to_wide_buf(url, wurl, 1024);
    if (!wurl[0])
        return false;
    HINSTANCE r = ShellExecuteW(w->hwnd, L"open", wurl, NULL, NULL, SW_SHOWNORMAL);
    return (INT_PTR)r > 32;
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

/* Shows the support caption and link inside the Finish panel only after a successful install. */
static void sync_support_link(Win32Wizard *w)
{
    const char *url = shimmy_wizard_support_link(&w->state);
    if (!url) {
        ShowWindow(w->support_caption, SW_HIDE);
        ShowWindow(w->support_link, SW_HIDE);
        return;
    }
    RECT rc;
    GetClientRect(w->hwnd, &rc);
    int cx = SIDEBAR_W + 32;
    int cw = rc.right - SIDEBAR_W - 64;
    wchar_t wurl[1024];
    utf8_to_wide_buf(url, wurl, 1024);
    int lw = text_width(w->hwnd, w->font_link, wurl);
    if (lw > cw - 48)
        lw = cw - 48;
    SetWindowTextW(w->support_link, wurl);
    MoveWindow(w->support_link, cx + 32, SUPPORT_PANEL_Y + 34, lw + 2, 22, TRUE);
    MoveWindow(w->support_caption, cx + 32, SUPPORT_PANEL_Y + 10, cw - 48, 20, TRUE);
    ShowWindow(w->support_caption, SW_SHOW);
    ShowWindow(w->support_link, SW_SHOW);
}

/* Refills the multi-media list box from the wizard state. */
static void sync_media_list(Win32Wizard *w)
{
    SendMessageW(w->list_media, WM_SETREDRAW, FALSE, 0);
    SendMessageW(w->list_media, LB_RESETCONTENT, 0, 0);
    char row[SHIMMY_PATH_MAX + 160];
    wchar_t wrow[SHIMMY_PATH_MAX + 160];
    for (size_t i = 0; i < w->state.media_count; ++i) {
        shimmy_wizard_media_row_text(&w->state.media_items[i], row, sizeof row);
        utf8_to_wide_buf(row, wrow, (int)(sizeof wrow / sizeof wrow[0]));
        SendMessageW(w->list_media, LB_ADDSTRING, 0, (LPARAM)wrow);
    }
    SendMessageW(w->list_media, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(w->list_media, NULL, TRUE);
}

static void sync_controls_visibility(Win32Wizard *w)
{
    ShimmyWizardStep step = w->state.step;

    bool multi = w->state.desc && w->state.desc->multi_media;
    ShowWindow(w->edit_media, (step == SHIMMY_STEP_SELECT_MEDIA && !multi) ? SW_SHOW : SW_HIDE);
    ShowWindow(w->btn_browse_media, step == SHIMMY_STEP_SELECT_MEDIA ? SW_SHOW : SW_HIDE);
    ShowWindow(w->list_media, (step == SHIMMY_STEP_SELECT_MEDIA && multi) ? SW_SHOW : SW_HIDE);
    ShowWindow(w->btn_clear_media, (step == SHIMMY_STEP_SELECT_MEDIA && multi) ? SW_SHOW : SW_HIDE);
    if (multi) {
        EnableWindow(w->btn_browse_media, w->state.media_count < SHIMMY_MAX_MEDIA_ITEMS);
        EnableWindow(w->btn_clear_media, w->state.media_count > 0);
        sync_media_list(w);
    }

    ShowWindow(w->edit_dir, step == SHIMMY_STEP_DESTINATION ? SW_SHOW : SW_HIDE);
    ShowWindow(w->btn_browse_dir, step == SHIMMY_STEP_DESTINATION ? SW_SHOW : SW_HIDE);
    ShowWindow(w->chk_desktop, step == SHIMMY_STEP_DESTINATION ? SW_SHOW : SW_HIDE);
    ShowWindow(w->chk_menu, step == SHIMMY_STEP_DESTINATION ? SW_SHOW : SW_HIDE);
    ShowWindow(w->chk_portable, step == SHIMMY_STEP_DESTINATION ? SW_SHOW : SW_HIDE);
    EnableWindow(w->chk_desktop, !w->state.portable_mode);
    EnableWindow(w->chk_menu, !w->state.portable_mode);
    SendMessageW(w->chk_portable, BM_SETCHECK, w->state.portable_mode ? BST_CHECKED : BST_UNCHECKED, 0);

    ShowWindow(w->progress_bar, step == SHIMMY_STEP_INSTALLING ? SW_SHOW : SW_HIDE);
    ShowWindow(w->chk_launch,
               (step == SHIMMY_STEP_FINISH && w->state.install_succeeded) ? SW_SHOW : SW_HIDE);
    sync_support_link(w);

    EnableWindow(w->btn_cancel, step != SHIMMY_STEP_INSTALLING);
    EnableWindow(w->btn_back, shimmy_wizard_can_go_back(&w->state));
    EnableWindow(w->btn_next, shimmy_wizard_can_go_next(&w->state));

    if (step == SHIMMY_STEP_READY)
        SetWindowTextW(w->btn_next, L"Install");
    else if (step == SHIMMY_STEP_FINISH)
        SetWindowTextW(w->btn_next, L"Finish");
    else
        SetWindowTextW(w->btn_next, L"Next");

    SendMessageW(w->chk_desktop, BM_SETCHECK, !w->state.portable_mode && w->state.create_desktop_shortcut ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(w->chk_menu, BM_SETCHECK, !w->state.portable_mode && w->state.create_menu_shortcut ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(w->chk_launch, BM_SETCHECK, w->state.launch_on_finish ? BST_CHECKED : BST_UNCHECKED, 0);

    wchar_t wbuf[SHIMMY_PATH_MAX];
    utf8_to_wide_buf(w->state.media_path, wbuf, SHIMMY_PATH_MAX);
    SetWindowTextW(w->edit_media, wbuf);
    utf8_to_wide_buf(w->state.install_dir, wbuf, SHIMMY_PATH_MAX);
    SetWindowTextW(w->edit_dir, wbuf);

    if (step == SHIMMY_STEP_INSTALLING)
        SendMessageW(w->progress_bar, PBM_SETPOS, (WPARAM)w->state.progress_percent, 0);

    InvalidateRect(w->hwnd, NULL, TRUE);
}

static void browse_for_media(Win32Wizard *w)
{
    wchar_t filter_buf[640];
    memset(filter_buf, 0, sizeof filter_buf);

    const char *label = (w->state.desc && w->state.desc->media_label) ? w->state.desc->media_label : "Game media";
    const char *pat = (w->state.desc && w->state.desc->media_filter) ? w->state.desc->media_filter : "*.*";

    wchar_t wlabel[128];
    wchar_t wpat[128];
    utf8_to_wide_buf(label, wlabel, 128);
    utf8_to_wide_buf(pat, wpat, 128);

    int pos = swprintf(filter_buf, 300, L"%ls (%ls)", wlabel, wpat);
    if (pos < 0)
        pos = 0;
    pos += 1;
    wcscpy(filter_buf + pos, wpat);
    pos += (int)wcslen(wpat) + 1;
    wcscpy(filter_buf + pos, L"All Files (*.*)");
    pos += (int)wcslen(L"All Files (*.*)") + 1;
    wcscpy(filter_buf + pos, L"*.*");

    wchar_t file_buf[MAX_PATH];
    file_buf[0] = L'\0';

    OPENFILENAMEW ofn;
    memset(&ofn, 0, sizeof ofn);
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = w->hwnd;
    ofn.lpstrFilter = filter_buf;
    ofn.lpstrFile = file_buf;
    ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY;

    if (GetOpenFileNameW(&ofn)) {
        char utf8_path[SHIMMY_PATH_MAX];
        wide_to_utf8_buf(file_buf, utf8_path, sizeof utf8_path);
        shimmy_wizard_choose_media(&w->state, utf8_path);
        sync_controls_visibility(w);
    }
}

static void browse_for_folder(Win32Wizard *w)
{
    BROWSEINFOW bi;
    memset(&bi, 0, sizeof bi);
    bi.hwndOwner = w->hwnd;
    bi.lpszTitle = L"Choose Install Folder";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_EDITBOX;

    PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi);
    if (pidl) {
        wchar_t path_buf[MAX_PATH];
        if (SHGetPathFromIDListW(pidl, path_buf)) {
            char utf8_path[SHIMMY_PATH_MAX];
            wide_to_utf8_buf(path_buf, utf8_path, sizeof utf8_path);
            shimmy_wizard_set_destination(&w->state, utf8_path);
            sync_controls_visibility(w);
        }
        CoTaskMemFree(pidl);
    }
}

static void draw_version_badge_gdi(HDC hdc, Win32Wizard *w, RECT r)
{
    COLORREF bg = RGB(0xEE, 0xF2, 0xF6);
    COLORREF border = RGB(0xCB, 0xD5, 0xE1);
    COLORREF dot = RGB(0x64, 0x74, 0x8B);
    COLORREF fg = RGB(0x33, 0x41, 0x55);

    if (w->state.version_summary.tone == SHIMMY_TONE_POSITIVE) {
        bg = RGB(0xE7, 0xF7, 0xEE);
        border = RGB(0x86, 0xEF, 0xAC);
        dot = RGB(0x16, 0xA3, 0x4A);
        fg = RGB(0x14, 0x53, 0x2D);
    } else if (w->state.version_summary.tone == SHIMMY_TONE_WARNING) {
        bg = RGB(0xFE, 0xF3, 0xC7);
        border = RGB(0xFC, 0xD3, 0x4D);
        dot = RGB(0xD9, 0x77, 0x06);
        fg = RGB(0x78, 0x35, 0x0F);
    }

    HBRUSH br = CreateSolidBrush(bg);
    HPEN pen = CreatePen(PS_SOLID, 1, border);
    HGDIOBJ old_br = SelectObject(hdc, br);
    HGDIOBJ old_pen = SelectObject(hdc, pen);
    RoundRect(hdc, r.left, r.top, r.right, r.bottom, 10, 10);
    SelectObject(hdc, old_br);
    SelectObject(hdc, old_pen);
    DeleteObject(br);
    DeleteObject(pen);

    HBRUSH dbr = CreateSolidBrush(dot);
    HPEN dpen = CreatePen(PS_SOLID, 1, dot);
    old_br = SelectObject(hdc, dbr);
    old_pen = SelectObject(hdc, dpen);
    Ellipse(hdc, r.left + 14, r.top + 17, r.left + 26, r.top + 29);
    SelectObject(hdc, old_br);
    SelectObject(hdc, old_pen);
    DeleteObject(dbr);
    DeleteObject(dpen);

    char msg[256];
    const char *lbl = w->state.version_summary.label ? w->state.version_summary.label : "Install";
    const char *tver = (w->state.desc && w->state.desc->version) ? w->state.desc->version : "";
    if (w->state.installed_version[0])
        snprintf(msg, sizeof msg, "%s: %s -> %s", lbl, w->state.installed_version, tver);
    else
        snprintf(msg, sizeof msg, "%s: %s", lbl, tver);

    wchar_t wmsg[256];
    utf8_to_wide_buf(msg, wmsg, 256);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, fg);
    SelectObject(hdc, w->font_bold);
    RECT tr = {r.left + 36, r.top + 13, r.right - 12, r.bottom - 8};
    DrawTextW(hdc, wmsg, -1, &tr, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
}

static void paint_wizard(HWND hwnd, Win32Wizard *w)
{
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hwnd, &ps);

    RECT client;
    GetClientRect(hwnd, &client);

    uint32_t accent_rgb = (w->state.desc && w->state.desc->accent_rgb) ? w->state.desc->accent_rgb : 0x2563EBu;
    COLORREF accent = rgb_to_colorref(accent_rgb);

    /* Left branded dark sidebar */
    RECT sb = {0, 0, SIDEBAR_W, client.bottom};
    HBRUSH br_dark = CreateSolidBrush(RGB(0x14, 0x18, 0x21));
    FillRect(hdc, &sb, br_dark);
    DeleteObject(br_dark);

    RECT stripe = {0, 0, SIDEBAR_W, 6};
    HBRUSH br_accent = CreateSolidBrush(accent);
    FillRect(hdc, &stripe, br_accent);

    /* Right light content pane */
    RECT content = {SIDEBAR_W, 0, client.right, client.bottom};
    FillRect(hdc, &content, w->brush_content);

    /* Divider lines */
    HBRUSH br_div = CreateSolidBrush(RGB(0xE2, 0xE8, 0xF0));
    RECT vdiv = {SIDEBAR_W, 0, SIDEBAR_W + 1, client.bottom};
    RECT bdiv = {SIDEBAR_W, client.bottom - 68, client.right, client.bottom - 67};
    FillRect(hdc, &vdiv, br_div);
    FillRect(hdc, &bdiv, br_div);

    /* Sidebar brand icon, title, version pill. The media's own icon wins, then the descriptor's
     * installer icon, then an accent square with the title's first letter. */
    HGDIOBJ old_br;
    HGDIOBJ old_pen;
    const char *title_utf8 = shimmy_display_title(w->state.desc);
    SetBkMode(hdc, TRANSPARENT);
    if (w->state.extracted_icon_rgba && w->state.extracted_icon_w > 0 && w->state.extracted_icon_h > 0) {
        uint8_t media_icon[48 * 48 * 4];
        shimmy_rgba_scale(w->state.extracted_icon_rgba, w->state.extracted_icon_w, w->state.extracted_icon_h,
                          media_icon, 48, 48);
        shimmy_win32_paint_icon(hdc, 24, 28, 48, media_icon, RGB(0x14, 0x18, 0x21));
    } else if (w->has_icon) {
        shimmy_win32_paint_icon(hdc, 24, 28, 48, w->icon, RGB(0x14, 0x18, 0x21));
    } else {
        HPEN p_accent = CreatePen(PS_SOLID, 1, accent);
        old_br = SelectObject(hdc, br_accent);
        old_pen = SelectObject(hdc, p_accent);
        RoundRect(hdc, 24, 28, 72, 76, 12, 12);
        SelectObject(hdc, old_br);
        SelectObject(hdc, old_pen);
        DeleteObject(p_accent);
        SetTextColor(hdc, RGB(255, 255, 255));
        SelectObject(hdc, w->font_title);
        wchar_t mono[2] = {(wchar_t)towupper((wint_t)(unsigned char)title_utf8[0]), L'\0'};
        RECT mono_r = {24, 34, 72, 72};
        DrawTextW(hdc, mono, 1, &mono_r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
    SetTextColor(hdc, RGB(255, 255, 255));
    SelectObject(hdc, w->font_title);

    wchar_t wtitle[128];
    utf8_to_wide_buf(title_utf8, wtitle, 128);
    RECT title_r = {24, 90, SIDEBAR_W - 20, 120};
    DrawTextW(hdc, wtitle, -1, &title_r, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);

    char ver_str[64];
    snprintf(ver_str, sizeof ver_str, "v%s",
             (w->state.desc && w->state.desc->version) ? w->state.desc->version : "0.0.0");
    wchar_t wver[64];
    utf8_to_wide_buf(ver_str, wver, 64);
    SelectObject(hdc, w->font_regular);
    SetTextColor(hdc, RGB(0xCB, 0xD5, 0xE1));
    RECT ver_r = {24, 122, SIDEBAR_W - 20, 146};
    DrawTextW(hdc, wver, -1, &ver_r, DT_LEFT | DT_SINGLELINE);

    /* 5-step vertical rail */
    int rail_y = 176;
    for (int i = 0; i < (int)SHIMMY_STEP_COUNT; ++i) {
        ShimmyWizardStep s = (ShimmyWizardStep)i;
        bool active = (s == w->state.step);
        bool done = (i < (int)w->state.step) || (w->state.step == SHIMMY_STEP_FINISH && w->state.install_succeeded);

        COLORREF dot_col = active ? accent : (done ? RGB(0x16, 0xA3, 0x4A) : RGB(0x26, 0x2E, 0x40));
        HBRUSH dbr = CreateSolidBrush(dot_col);
        HPEN dpen = CreatePen(PS_SOLID, 1, dot_col);
        old_br = SelectObject(hdc, dbr);
        old_pen = SelectObject(hdc, dpen);
        Ellipse(hdc, 24, rail_y, 48, rail_y + 24);
        SelectObject(hdc, old_br);
        SelectObject(hdc, old_pen);
        DeleteObject(dbr);
        DeleteObject(dpen);

        wchar_t num[4];
        swprintf(num, 4, L"%d", i + 1);
        SetTextColor(hdc, (active || done) ? RGB(255, 255, 255) : RGB(0x94, 0xA3, 0xB8));
        SelectObject(hdc, w->font_bold);
        RECT nr = {24, rail_y, 48, rail_y + 24};
        DrawTextW(hdc, num, -1, &nr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

        wchar_t wstep[64];
        utf8_to_wide_buf(shimmy_wizard_step_title(s), wstep, 64);
        SetTextColor(hdc, active ? RGB(255, 255, 255) : (done ? RGB(0xCB, 0xD5, 0xE1) : RGB(0x64, 0x74, 0x8B)));
        SelectObject(hdc, active ? w->font_bold : w->font_regular);
        RECT sr = {58, rail_y + 2, SIDEBAR_W - 14, rail_y + 24};
        DrawTextW(hdc, wstep, -1, &sr, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);

        rail_y += 46;
    }

    /* Right pane header */
    int cx = SIDEBAR_W + 32;
    int cw = client.right - SIDEBAR_W - 64;

    wchar_t whead[128];
    wchar_t wsub[256];
    utf8_to_wide_buf(shimmy_wizard_step_title(w->state.step), whead, 128);
    utf8_to_wide_buf(shimmy_wizard_step_subtitle(w->state.step), wsub, 256);

    SelectObject(hdc, w->font_title);
    SetTextColor(hdc, RGB(0x0F, 0x17, 0x2A));
    RECT hr = {cx, 28, cx + cw, 58};
    DrawTextW(hdc, whead, -1, &hr, DT_LEFT | DT_SINGLELINE);

    SelectObject(hdc, w->font_regular);
    SetTextColor(hdc, RGB(0x47, 0x55, 0x69));
    RECT subr = {cx, 60, cx + cw, 84};
    DrawTextW(hdc, wsub, -1, &subr, DT_LEFT | DT_SINGLELINE);

    RECT hdiv = {cx, 90, cx + cw, 91};
    FillRect(hdc, &hdiv, br_div);

    /* Step-specific text and version badges */
    if (w->state.step == SHIMMY_STEP_SELECT_MEDIA) {
        char lbl[192];
        snprintf(lbl, sizeof lbl, "%s (%s)",
                 (w->state.desc && w->state.desc->media_label) ? w->state.desc->media_label : "Game media",
                 (w->state.desc && w->state.desc->media_filter) ? w->state.desc->media_filter : "*.*");
        wchar_t wlbl[192];
        utf8_to_wide_buf(lbl, wlbl, 192);
        SetTextColor(hdc, RGB(0x1E, 0x29, 0x3B));
        RECT lr = {cx, 112, cx + cw, 134};
        DrawTextW(hdc, wlbl, -1, &lr, DT_LEFT | DT_SINGLELINE);

        bool multi = w->state.desc && w->state.desc->multi_media;
        const char *st = w->state.media_status[0] ? w->state.media_status
                                                  : (multi ? "Add original game media to continue."
                                                           : "Select original game media to continue.");
        wchar_t wst[256];
        utf8_to_wide_buf(st, wst, 256);
        bool failed = multi ? w->state.media_error : (!w->state.media_valid && w->state.media_path[0]);
        SetTextColor(hdc, failed ? RGB(0x99, 0x1B, 0x1B)
                                 : (w->state.media_valid ? RGB(0x14, 0x53, 0x2D) : RGB(0x47, 0x55, 0x69)));
        int st_y = multi ? MEDIA_LIST_Y + MEDIA_LIST_H + 14 : 196;
        RECT str = {cx, st_y, cx + cw, st_y + 40};
        DrawTextW(hdc, wst, -1, &str, DT_LEFT | DT_WORDBREAK);
    } else if (w->state.step == SHIMMY_STEP_DESTINATION) {
        SetTextColor(hdc, RGB(0x1E, 0x29, 0x3B));
        RECT lr = {cx, 112, cx + cw, 134};
        DrawTextW(hdc, L"Install folder", -1, &lr, DT_LEFT | DT_SINGLELINE);

        RECT badge = {cx, 186, cx + cw, 234};
        draw_version_badge_gdi(hdc, w, badge);
    } else if (w->state.step == SHIMMY_STEP_READY) {
        char media[SHIMMY_PATH_MAX];
        if (w->state.desc && w->state.desc->multi_media)
            snprintf(media, sizeof media, "%u item%s", (unsigned)w->state.media_count,
                     w->state.media_count == 1 ? "" : "s");
        else
            snprintf(media, sizeof media, "%s", w->state.media_path);
        char sum[SHIMMY_PATH_MAX * 2 + 256];
        snprintf(sum, sizeof sum,
                 "Media: %s\nDestination: %s\nMode: %s\nShortcuts: Desktop=%s, Start Menu=%s (zero arguments)",
                 media,
                 w->state.install_dir,
                 w->state.portable_mode ? "Portable" : "Standard",
                 !w->state.portable_mode && w->state.create_desktop_shortcut ? "Yes" : "No",
                 !w->state.portable_mode && w->state.create_menu_shortcut ? "Yes" : "No");
        wchar_t wsum[SHIMMY_PATH_MAX * 2 + 256];
        utf8_to_wide_buf(sum, wsum, (int)(sizeof wsum / sizeof wsum[0]));
        SetTextColor(hdc, RGB(0x0F, 0x17, 0x2A));
        RECT sr = {cx, 116, cx + cw, 220};
        DrawTextW(hdc, wsum, -1, &sr, DT_LEFT | DT_WORDBREAK);

        RECT badge = {cx, 236, cx + cw, 284};
        draw_version_badge_gdi(hdc, w, badge);
    } else if (w->state.step == SHIMMY_STEP_INSTALLING) {
        wchar_t wstage[256];
        utf8_to_wide_buf(w->state.progress_stage[0] ? w->state.progress_stage : "Installing...", wstage, 256);
        SetTextColor(hdc, RGB(0x1E, 0x29, 0x3B));
        RECT sr = {cx, 130, cx + cw, 156};
        DrawTextW(hdc, wstage, -1, &sr, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
    } else if (w->state.step == SHIMMY_STEP_FINISH) {
        char fmsg[SHIMMY_PATH_MAX + 256];
        if (w->state.install_succeeded) {
            snprintf(fmsg, sizeof fmsg, "%s is ready to play.\n%s",
                     title_utf8, w->state.installed_binary_path);
            SetTextColor(hdc, RGB(0x14, 0x53, 0x2D));
        } else {
            snprintf(fmsg, sizeof fmsg, "Installation did not complete.\n%s",
                     w->state.error_message[0] ? w->state.error_message : "Unknown error.");
            SetTextColor(hdc, RGB(0x99, 0x1B, 0x1B));
        }
        wchar_t wfmsg[SHIMMY_PATH_MAX + 256];
        utf8_to_wide_buf(fmsg, wfmsg, (int)(sizeof wfmsg / sizeof wfmsg[0]));
        SelectObject(hdc, w->font_bold);
        RECT fr = {cx, 120, cx + cw, 196};
        DrawTextW(hdc, wfmsg, -1, &fr, DT_LEFT | DT_WORDBREAK);

        if (shimmy_wizard_support_link(&w->state)) {
            HBRUSH card = CreateSolidBrush(RGB(0xFF, 0xFF, 0xFF));
            HPEN card_pen = CreatePen(PS_SOLID, 1, RGB(0xE2, 0xE8, 0xF0));
            old_br = SelectObject(hdc, card);
            old_pen = SelectObject(hdc, card_pen);
            RoundRect(hdc, cx, SUPPORT_PANEL_Y, cx + cw, SUPPORT_PANEL_Y + SUPPORT_PANEL_H, 10, 10);
            SelectObject(hdc, br_accent);
            HPEN mark_pen = CreatePen(PS_SOLID, 1, accent);
            SelectObject(hdc, mark_pen);
            Ellipse(hdc, cx + 16, SUPPORT_PANEL_Y + 15, cx + 24, SUPPORT_PANEL_Y + 23);
            SelectObject(hdc, old_br);
            SelectObject(hdc, old_pen);
            DeleteObject(card);
            DeleteObject(card_pen);
            DeleteObject(mark_pen);
        }
    }

    DeleteObject(br_accent);
    DeleteObject(br_div);
    EndPaint(hwnd, &ps);
}

static LRESULT CALLBACK wizard_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    Win32Wizard *w = (Win32Wizard *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);

    switch (msg) {
    case WM_CREATE: {
        CREATESTRUCTW *cs = (CREATESTRUCTW *)lp;
        w = (Win32Wizard *)cs->lpCreateParams;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)w);
        w->hwnd = hwnd;

        w->font_regular = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                      DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                      CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
        w->font_bold = CreateFontW(-14, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                   DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                   CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
        w->font_title = CreateFontW(-22, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                    DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                    CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
        w->font_link = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, TRUE, FALSE,
                                   DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                   CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
        w->brush_content = CreateSolidBrush(RGB(0xF8, 0xFA, 0xFC));
        w->brush_card = CreateSolidBrush(RGB(0xFF, 0xFF, 0xFF));
        w->has_icon = shimmy_brand_icon_rgba(w->state.desc, false, 48, w->icon);

        RECT rc;
        GetClientRect(hwnd, &rc);
        int cx = SIDEBAR_W + 32;
        int cw = rc.right - SIDEBAR_W - 64;
        int bar_y = rc.bottom - 52;

        w->edit_media = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                        WS_CHILD | ES_AUTOHSCROLL | ES_READONLY,
                                        cx, 140, cw - 114, 30, hwnd, (HMENU)IDC_EDIT_MEDIA, NULL, NULL);
        bool multi = w->state.desc && w->state.desc->multi_media;
        w->btn_browse_media = CreateWindowW(L"BUTTON", multi ? L"Add..." : L"Browse...",
                                            WS_CHILD | BS_PUSHBUTTON,
                                            cx + cw - 104, 140, 104, 30, hwnd, (HMENU)IDC_BTN_BROWSE_MEDIA, NULL, NULL);
        w->list_media = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", L"",
                                        WS_CHILD | WS_VSCROLL | LBS_NOINTEGRALHEIGHT | LBS_NOSEL,
                                        cx, MEDIA_LIST_Y, cw - 114, MEDIA_LIST_H, hwnd,
                                        (HMENU)IDC_LIST_MEDIA, NULL, NULL);
        w->btn_clear_media = CreateWindowW(L"BUTTON", L"Clear", WS_CHILD | BS_PUSHBUTTON,
                                           cx + cw - 104, 178, 104, 30, hwnd, (HMENU)IDC_BTN_CLEAR_MEDIA, NULL, NULL);

        w->edit_dir = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                      WS_CHILD | ES_AUTOHSCROLL,
                                      cx, 140, cw - 114, 30, hwnd, (HMENU)IDC_EDIT_DIR, NULL, NULL);
        w->btn_browse_dir = CreateWindowW(L"BUTTON", L"Folder...",
                                          WS_CHILD | BS_PUSHBUTTON,
                                          cx + cw - 104, 140, 104, 30, hwnd, (HMENU)IDC_BTN_BROWSE_DIR, NULL, NULL);

        w->chk_desktop = CreateWindowW(L"BUTTON", L"Create Desktop shortcut",
                                       WS_CHILD | BS_AUTOCHECKBOX,
                                       cx, 256, cw, 24, hwnd, (HMENU)IDC_CHK_DESKTOP, NULL, NULL);
        w->chk_menu = CreateWindowW(L"BUTTON", L"Create Start Menu shortcut",
                                    WS_CHILD | BS_AUTOCHECKBOX,
                                    cx, 288, cw, 24, hwnd, (HMENU)IDC_CHK_MENU, NULL, NULL);
        w->chk_portable = CreateWindowW(L"BUTTON", L"Install portable mode",
                                        WS_CHILD | BS_AUTOCHECKBOX,
                                        cx, 320, cw, 24, hwnd, (HMENU)IDC_CHK_PORTABLE, NULL, NULL);

        w->progress_bar = CreateWindowExW(0, PROGRESS_CLASSW, NULL,
                                          WS_CHILD | PBS_SMOOTH,
                                          cx, 166, cw, 24, hwnd, (HMENU)IDC_PROGRESS_BAR, NULL, NULL);
        SendMessageW(w->progress_bar, PBM_SETRANGE, 0, MAKELPARAM(0, 100));

        wchar_t launch_lbl[160];
        wchar_t wtitle[128];
        utf8_to_wide_buf((w->state.desc && w->state.desc->title) ? w->state.desc->title : "Game", wtitle, 128);
        swprintf(launch_lbl, 160, L"Launch %ls now", wtitle);
        w->chk_launch = CreateWindowW(L"BUTTON", launch_lbl,
                                      WS_CHILD | BS_AUTOCHECKBOX,
                                      cx, 214, cw, 24, hwnd, (HMENU)IDC_CHK_LAUNCH, NULL, NULL);

        wchar_t wcaption[96];
        utf8_to_wide_buf(SHIMMY_SUPPORT_CAPTION, wcaption, 96);
        w->support_caption = CreateWindowW(L"STATIC", wcaption, WS_CHILD | SS_LEFT | SS_NOPREFIX,
                                           cx + 32, SUPPORT_PANEL_Y + 10, cw - 48, 20, hwnd,
                                           (HMENU)IDC_SUPPORT_CAPTION, NULL, NULL);
        w->support_link = CreateWindowW(L"STATIC", L"", WS_CHILD | SS_LEFT | SS_NOPREFIX | SS_NOTIFY,
                                        cx + 32, SUPPORT_PANEL_Y + 34, cw - 48, 22, hwnd,
                                        (HMENU)IDC_SUPPORT_LINK, NULL, NULL);

        w->btn_cancel = CreateWindowW(L"BUTTON", L"Cancel", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                      cx, bar_y, 96, 34, hwnd, (HMENU)IDC_BTN_CANCEL, NULL, NULL);
        w->btn_back = CreateWindowW(L"BUTTON", L"Back", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                    rc.right - 32 - 116 - 12 - 96, bar_y, 96, 34, hwnd, (HMENU)IDC_BTN_BACK, NULL, NULL);
        w->btn_next = CreateWindowW(L"BUTTON", L"Next", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
                                    rc.right - 32 - 116, bar_y, 116, 34, hwnd, (HMENU)IDC_BTN_NEXT, NULL, NULL);

        HWND ctrls[] = {
            w->edit_media, w->btn_browse_media, w->list_media, w->btn_clear_media, w->edit_dir, w->btn_browse_dir,
            w->chk_desktop, w->chk_menu, w->chk_portable, w->chk_launch,
            w->btn_cancel, w->btn_back, w->btn_next
        };
        for (size_t i = 0; i < sizeof ctrls / sizeof ctrls[0]; ++i)
            SendMessageW(ctrls[i], WM_SETFONT, (WPARAM)w->font_regular, TRUE);
        SendMessageW(w->support_caption, WM_SETFONT, (WPARAM)w->font_regular, TRUE);
        SendMessageW(w->support_link, WM_SETFONT, (WPARAM)w->font_link, TRUE);

        sync_controls_visibility(w);
        return 0;
    }

    case WM_SETCURSOR:
        if (w && (HWND)wp == w->support_link) {
            SetCursor(LoadCursorW(NULL, IDC_HAND));
            return TRUE;
        }
        break;

    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN:
        if (w) {
            SetBkMode((HDC)wp, TRANSPARENT);
            if ((HWND)lp == w->support_link) {
                SetTextColor((HDC)wp, rgb_to_colorref(SHIMMY_LINK_RGB));
                return (LRESULT)w->brush_card;
            }
            if ((HWND)lp == w->support_caption) {
                SetTextColor((HDC)wp, RGB(0x47, 0x55, 0x69));
                return (LRESULT)w->brush_card;
            }
            return (LRESULT)w->brush_content;
        }
        break;

    case WM_COMMAND: {
        if (!w)
            break;
        int id = LOWORD(wp);
        int code = HIWORD(wp);
        if (id == IDC_BTN_BROWSE_MEDIA) {
            browse_for_media(w);
        } else if (id == IDC_BTN_CLEAR_MEDIA) {
            shimmy_wizard_clear_media(&w->state);
            sync_controls_visibility(w);
        } else if (id == IDC_BTN_BROWSE_DIR) {
            browse_for_folder(w);
        } else if (id == IDC_EDIT_DIR && code == EN_CHANGE) {
            wchar_t wdir[SHIMMY_PATH_MAX];
            GetWindowTextW(w->edit_dir, wdir, SHIMMY_PATH_MAX);
            char udir[SHIMMY_PATH_MAX];
            wide_to_utf8_buf(wdir, udir, sizeof udir);
            shimmy_wizard_set_destination(&w->state, udir);
            EnableWindow(w->btn_next, shimmy_wizard_can_go_next(&w->state));
            InvalidateRect(hwnd, NULL, FALSE);
        } else if (id == IDC_CHK_PORTABLE) {
            w->state.portable_mode = (SendMessageW(w->chk_portable, BM_GETCHECK, 0, 0) == BST_CHECKED);
            sync_controls_visibility(w);
        } else if (id == IDC_CHK_DESKTOP) {
            w->state.create_desktop_shortcut = (SendMessageW(w->chk_desktop, BM_GETCHECK, 0, 0) == BST_CHECKED);
        } else if (id == IDC_CHK_MENU) {
            w->state.create_menu_shortcut = (SendMessageW(w->chk_menu, BM_GETCHECK, 0, 0) == BST_CHECKED);
        } else if (id == IDC_CHK_LAUNCH) {
            w->state.launch_on_finish = (SendMessageW(w->chk_launch, BM_GETCHECK, 0, 0) == BST_CHECKED);
        } else if (id == IDC_SUPPORT_LINK && code == STN_CLICKED) {
            shimmy_wizard_open_support_link(&w->state, win32_open_url, w);
        } else if (id == IDC_BTN_CANCEL) {
            if (!w->worker_active)
                DestroyWindow(hwnd);
        } else if (id == IDC_BTN_BACK) {
            if (shimmy_wizard_go_back(&w->state))
                sync_controls_visibility(w);
        } else if (id == IDC_BTN_NEXT) {
            if (w->state.step == SHIMMY_STEP_READY && !w->worker_active) {
                w->state.step = SHIMMY_STEP_INSTALLING;
                w->worker_active = true;
                sync_controls_visibility(w);
                w->worker_thread = CreateThread(NULL, 0, win32_install_thread, w, 0, NULL);
            } else if (w->state.step == SHIMMY_STEP_FINISH) {
                if (w->state.install_succeeded && w->state.launch_on_finish)
                    w->launch_after_close = true;
                DestroyWindow(hwnd);
            } else if (shimmy_wizard_go_next(&w->state)) {
                sync_controls_visibility(w);
            }
        }
        return 0;
    }

    case WM_SHIMMY_PROGRESS:
        if (w) {
            SendMessageW(w->progress_bar, PBM_SETPOS, wp, 0);
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;

    case WM_SHIMMY_DONE:
        if (w) {
            if (w->worker_thread) {
                WaitForSingleObject(w->worker_thread, INFINITE);
                CloseHandle(w->worker_thread);
                w->worker_thread = NULL;
            }
            w->worker_active = false;
            sync_controls_visibility(w);
        }
        return 0;

    case WM_PAINT:
        if (w) {
            paint_wizard(hwnd, w);
            return 0;
        }
        break;

    case WM_CLOSE:
        if (w && w->worker_active)
            return 0;
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        if (w) {
            if (w->font_regular) DeleteObject(w->font_regular);
            if (w->font_bold) DeleteObject(w->font_bold);
            if (w->font_title) DeleteObject(w->font_title);
            if (w->font_link) DeleteObject(w->font_link);
            if (w->brush_content) DeleteObject(w->brush_content);
            if (w->brush_card) DeleteObject(w->brush_card);
        }
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int shimmy_run_gui(const ShimmyGameDescriptor *desc)
{
    if (!desc)
        return 1;

    INITCOMMONCONTROLSEX icc;
    icc.dwSize = sizeof icc;
    icc.dwICC = ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES;
    InitCommonControlsEx(&icc);

    HINSTANCE hinst = GetModuleHandleW(NULL);
    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof wc);
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = wizard_wndproc;
    wc.hInstance = hinst;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = L"ShimmyWizardWindow";
    RegisterClassExW(&wc);

    Win32Wizard wiz;
    memset(&wiz, 0, sizeof wiz);
    shimmy_wizard_init(&wiz.state, desc);

    wchar_t wtitle[160];
    char title_utf8[160];
    snprintf(title_utf8, sizeof title_utf8, "%s Setup", shimmy_display_title(desc));
    utf8_to_wide_buf(title_utf8, wtitle, 160);

    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT wr = {0, 0, WIN_W, WIN_H};
    AdjustWindowRect(&wr, style, FALSE);

    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, wtitle, style,
                                CW_USEDEFAULT, CW_USEDEFAULT,
                                wr.right - wr.left, wr.bottom - wr.top,
                                NULL, NULL, hinst, &wiz);
    if (!hwnd) {
        shimmy_wizard_destroy(&wiz.state);
        return 1;
    }

    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (wiz.launch_after_close)
        shimmy_wizard_launch_installed_game(&wiz.state);

    shimmy_wizard_destroy(&wiz.state);
    return 0;
}

#endif
