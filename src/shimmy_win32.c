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

#include "shimmy_win32_badge.h"
#include "shimmy_win32_icon.h"
#include "shimmy_win32_text.h"
#include "shimmy_wizard_internal.h"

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
#define IDC_SUPPORT_LINK 1013
#define IDC_LIST_MEDIA 1014
#define IDC_BTN_CLEAR_MEDIA 1015
#define IDC_CHK_PORTABLE 1016
#define IDC_EDIT_LOG 1017
#define IDC_PARSE_BAR 1018

/* The step body starts under the title and its divider, as on Linux. Steps carry no subtitle. */
#define BODY_Y SHIMMY_RENDER_BODY_Y

/* Multi-media list box on Welcome. The status line sits under it. */
#define MEDIA_LIST_Y (BODY_Y + 28)
#define MEDIA_LIST_H 132

#define WM_SHIMMY_PROGRESS (WM_APP + 1)
#define WM_SHIMMY_DONE (WM_APP + 2)

typedef struct {
    ShimmyWizardState state; /* What the window shows. Only the window thread touches it. */
    ShimmyWizardState work;  /* What the worker thread runs on. */
    ShimmyWizardState shown; /* The last progress of the worker, guarded by shown_lock. */
    bool has_shown;
    SRWLOCK shown_lock;
    HWND hwnd;
    HFONT font_regular;
    HFONT font_bold;
    HFONT font_title;
    HFONT font_message;
    HBRUSH brush_content;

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
    HWND edit_log;   /* Parsing: the scrolling log, one entry per phase per ROM. */
    HWND parse_bar;  /* Parsing: the one overall bar across every ROM. */
    HWND support_link; /* The clickable support badge. */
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

static void wide_to_utf8_buf(const wchar_t *src, char *dst, int cap)
{
    if (!dst || cap <= 0)
        return;
    dst[0] = '\0';
    if (!src || !src[0])
        return;
    if (WideCharToMultiByte(CP_UTF8, 0, src, -1, dst, cap, NULL, NULL) <= 0)
        dst[0] = '\0';
}

static void win32_progress_cb(int percent, const char *stage, void *userdata)
{
    Win32Wizard *w = (Win32Wizard *)userdata;
    (void)stage;
    AcquireSRWLockExclusive(&w->shown_lock);
    w->shown = w->work;
    w->has_shown = true;
    ReleaseSRWLockExclusive(&w->shown_lock);
    PostMessageW(w->hwnd, WM_SHIMMY_PROGRESS, (WPARAM)percent, 0);
}

/* Runs Parsing or the install, by the step the wizard is on, then reports done. */
static DWORD WINAPI win32_worker_thread(LPVOID param)
{
    Win32Wizard *w = (Win32Wizard *)param;
    if (w->work.step == SHIMMY_STEP_PARSING)
        shimmy_wizard_parse_run(&w->work, win32_progress_cb, w);
    else
        shimmy_wizard_execute_install(&w->work, win32_progress_cb, w);
    PostMessageW(w->hwnd, WM_SHIMMY_DONE, 0, 0);
    return 0;
}

/* Fills the log textarea from the wizard log, scrolls it to the newest line and sets the one bar. */
static void sync_parse_view(Win32Wizard *w)
{
    char text[SHIMMY_PARSE_LOG_MAX * (SHIMMY_PARSE_LINE_MAX + 2) + 1];
    char crlf[sizeof text * 2];
    shimmy_wizard_parse_log_text(&w->state, text, sizeof text);
    size_t o = 0;
    for (const char *p = text; *p && o + 2 < sizeof crlf; ++p) {
        if (*p == '\n')
            crlf[o++] = '\r';
        crlf[o++] = *p;
    }
    crlf[o] = '\0';
    static wchar_t wtext[sizeof crlf];
    shimmy_win32_text(crlf, wtext, (int)(sizeof wtext / sizeof wtext[0]));
    SetWindowTextW(w->edit_log, wtext);
    SendMessageW(w->edit_log, WM_VSCROLL, SB_BOTTOM, 0);
    SendMessageW(w->parse_bar, PBM_SETPOS, (WPARAM)shimmy_wizard_parse_percent(&w->state), 0);
}

static void start_worker(Win32Wizard *w)
{
    if (w->worker_active)
        return;
    w->worker_active = true;
    w->work = w->state;
    w->has_shown = false;
    w->worker_thread = CreateThread(NULL, 0, win32_worker_thread, w, 0, NULL);
    if (!w->worker_thread) {
        /* Without a thread the job runs here and its last message ends it. */
        win32_worker_thread(w);
    }
}

static bool win32_open_url(const char *url, void *ctx)
{
    Win32Wizard *w = (Win32Wizard *)ctx;
    wchar_t wurl[1024];
    shimmy_win32_text(url, wurl, 1024);
    if (!wurl[0])
        return false;
    HINSTANCE r = ShellExecuteW(w->hwnd, L"open", wurl, NULL, NULL, SW_SHOWNORMAL);
    return (INT_PTR)r > 32;
}

/* Shows the support badge under the launch checkbox only after a successful install. */
static void sync_support_link(Win32Wizard *w)
{
    ShowWindow(w->support_link, shimmy_wizard_support_link(&w->state) ? SW_SHOW : SW_HIDE);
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
        shimmy_win32_text(row, wrow, (int)(sizeof wrow / sizeof wrow[0]));
        SendMessageW(w->list_media, LB_ADDSTRING, 0, (LPARAM)wrow);
    }
    SendMessageW(w->list_media, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(w->list_media, NULL, TRUE);
}

static void sync_controls_visibility(Win32Wizard *w)
{
    ShimmyWizardStep step = w->state.step;

    bool multi = w->state.desc && w->state.desc->multi_media;
    ShowWindow(w->edit_media, (step == SHIMMY_STEP_WELCOME && !multi) ? SW_SHOW : SW_HIDE);
    ShowWindow(w->btn_browse_media, step == SHIMMY_STEP_WELCOME ? SW_SHOW : SW_HIDE);
    ShowWindow(w->list_media, (step == SHIMMY_STEP_WELCOME && multi) ? SW_SHOW : SW_HIDE);
    ShowWindow(w->btn_clear_media, (step == SHIMMY_STEP_WELCOME && multi) ? SW_SHOW : SW_HIDE);
    if (multi) {
        EnableWindow(w->btn_browse_media, w->state.media_count < SHIMMY_MAX_MEDIA_ITEMS);
        EnableWindow(w->btn_clear_media, w->state.media_count > 0);
        sync_media_list(w);
    }

    ShowWindow(w->edit_dir, step == SHIMMY_STEP_OPTIONS ? SW_SHOW : SW_HIDE);
    ShowWindow(w->btn_browse_dir, step == SHIMMY_STEP_OPTIONS ? SW_SHOW : SW_HIDE);
    ShowWindow(w->chk_desktop, step == SHIMMY_STEP_OPTIONS ? SW_SHOW : SW_HIDE);
    ShowWindow(w->chk_menu, step == SHIMMY_STEP_OPTIONS ? SW_SHOW : SW_HIDE);
    ShowWindow(w->chk_portable, step == SHIMMY_STEP_OPTIONS ? SW_SHOW : SW_HIDE);
    EnableWindow(w->chk_desktop, !w->state.portable_mode);
    EnableWindow(w->chk_menu, !w->state.portable_mode);
    SendMessageW(w->chk_portable, BM_SETCHECK, w->state.portable_mode ? BST_CHECKED : BST_UNCHECKED, 0);

    ShowWindow(w->progress_bar, step == SHIMMY_STEP_INSTALL ? SW_SHOW : SW_HIDE);
    ShowWindow(w->edit_log, step == SHIMMY_STEP_PARSING ? SW_SHOW : SW_HIDE);
    ShowWindow(w->parse_bar, step == SHIMMY_STEP_PARSING ? SW_SHOW : SW_HIDE);
    if (step == SHIMMY_STEP_PARSING)
        sync_parse_view(w);
    ShowWindow(w->chk_launch,
               (step == SHIMMY_STEP_COMPLETE && w->state.install_succeeded) ? SW_SHOW : SW_HIDE);
    sync_support_link(w);

    EnableWindow(w->btn_cancel, !w->worker_active);
    EnableWindow(w->btn_back, !w->worker_active && shimmy_wizard_can_go_back(&w->state));
    EnableWindow(w->btn_next, !w->worker_active && shimmy_wizard_can_go_next(&w->state));

    wchar_t wnext[32];
    shimmy_win32_text(shimmy_wizard_next_label(&w->state), wnext, 32);
    SetWindowTextW(w->btn_next, wnext);

    SendMessageW(w->chk_desktop, BM_SETCHECK, !w->state.portable_mode && w->state.create_desktop_shortcut ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(w->chk_menu, BM_SETCHECK, !w->state.portable_mode && w->state.create_menu_shortcut ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(w->chk_launch, BM_SETCHECK, w->state.launch_on_finish ? BST_CHECKED : BST_UNCHECKED, 0);

    wchar_t wbuf[SHIMMY_PATH_MAX];
    shimmy_win32_text(w->state.media_path, wbuf, SHIMMY_PATH_MAX);
    SetWindowTextW(w->edit_media, wbuf);
    shimmy_win32_text(w->state.install_dir, wbuf, SHIMMY_PATH_MAX);
    SetWindowTextW(w->edit_dir, wbuf);

    if (step == SHIMMY_STEP_INSTALL)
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
    shimmy_win32_text(label, wlabel, 128);
    shimmy_win32_text(pat, wpat, 128);

    int pos = swprintf(filter_buf, 300, L"%ls (%ls)", wlabel, wpat);
    if (pos < 0)
        pos = 0;
    pos += 1;
    wcscpy(filter_buf + pos, wpat);
    pos += (int)wcslen(wpat) + 1;
    wcscpy(filter_buf + pos, L"All Files (*.*)");
    pos += (int)wcslen(L"All Files (*.*)") + 1;
    wcscpy(filter_buf + pos, L"*.*");

    wchar_t file_buf[SHIMMY_PATH_MAX];
    file_buf[0] = L'\0';

    OPENFILENAMEW ofn;
    memset(&ofn, 0, sizeof ofn);
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = w->hwnd;
    ofn.lpstrFilter = filter_buf;
    ofn.lpstrFile = file_buf;
    ofn.nMaxFile = SHIMMY_PATH_MAX;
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
    shimmy_win32_text(msg, wmsg, 256);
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

    /* Sidebar brand icon, title, version pill. The descriptor's installer icon, else an accent
     * square with the title's first letter. */
    HGDIOBJ old_br;
    HGDIOBJ old_pen;
    const char *title_utf8 = shimmy_display_title(w->state.desc);
    SetBkMode(hdc, TRANSPARENT);
    if (w->has_icon) {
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
        wchar_t mono[4];
        shimmy_win32_text(title_utf8, mono, 4);
        mono[0] = (wchar_t)towupper(mono[0]);
        mono[mono[0] >= 0xD800 && mono[0] <= 0xDBFF ? 2 : 1] = L'\0';
        RECT mono_r = {24, 34, 72, 72};
        DrawTextW(hdc, mono, -1, &mono_r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
    SetTextColor(hdc, RGB(255, 255, 255));
    SelectObject(hdc, w->font_title);

    wchar_t wtitle[128];
    shimmy_win32_text(title_utf8, wtitle, 128);
    RECT title_r = {24, 90, SIDEBAR_W - 20, 120};
    DrawTextW(hdc, wtitle, -1, &title_r, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);

    char ver_str[64];
    snprintf(ver_str, sizeof ver_str, "v%s",
             (w->state.desc && w->state.desc->version) ? w->state.desc->version : "0.0.0");
    wchar_t wver[64];
    shimmy_win32_text(ver_str, wver, 64);
    SelectObject(hdc, w->font_regular);
    SetTextColor(hdc, RGB(0xCB, 0xD5, 0xE1));
    RECT ver_r = {24, 122, SIDEBAR_W - 20, 146};
    DrawTextW(hdc, wver, -1, &ver_r, DT_LEFT | DT_SINGLELINE);

    /* 5-step vertical rail */
    int rail_y = 176;
    int rail_n = 0;
    for (int i = 0; i < (int)SHIMMY_STEP_COUNT; ++i) {
        ShimmyWizardStep s = (ShimmyWizardStep)i;
        /* An in place first run has no options page, so the rail leaves it out. */
        if (w->state.in_place && s == SHIMMY_STEP_OPTIONS)
            continue;
        bool active = (s == w->state.step);
        bool done = (i < (int)w->state.step) || (w->state.step == SHIMMY_STEP_COMPLETE && w->state.install_succeeded);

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
        swprintf(num, 4, L"%d", ++rail_n);
        SetTextColor(hdc, (active || done) ? RGB(255, 255, 255) : RGB(0x94, 0xA3, 0xB8));
        SelectObject(hdc, w->font_bold);
        RECT nr = {24, rail_y, 48, rail_y + 24};
        DrawTextW(hdc, num, -1, &nr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

        wchar_t wstep[64];
        shimmy_win32_text(shimmy_wizard_step_title(s), wstep, 64);
        SetTextColor(hdc, active ? RGB(255, 255, 255) : (done ? RGB(0xCB, 0xD5, 0xE1) : RGB(0x64, 0x74, 0x8B)));
        SelectObject(hdc, active ? w->font_bold : w->font_regular);
        RECT sr = {58, rail_y + 2, SIDEBAR_W - 14, rail_y + 24};
        DrawTextW(hdc, wstep, -1, &sr, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);

        rail_y += 46;
    }

    /* Right pane header */
    int cx = SIDEBAR_W + 32;
    int cw = client.right - SIDEBAR_W - 64;

    /* The step title alone, no subtitle. */
    wchar_t whead[128];
    shimmy_win32_text(shimmy_wizard_step_title(w->state.step), whead, 128);

    SelectObject(hdc, w->font_title);
    SetTextColor(hdc, RGB(0x0F, 0x17, 0x2A));
    RECT hr = {cx, 28, cx + cw, 58};
    DrawTextW(hdc, whead, -1, &hr, DT_LEFT | DT_SINGLELINE);
    SelectObject(hdc, w->font_regular);

    RECT hdiv = {cx, SHIMMY_RENDER_HEADER_DIVIDER_Y, cx + cw, SHIMMY_RENDER_HEADER_DIVIDER_Y + 1};
    FillRect(hdc, &hdiv, br_div);

    /* Step-specific text and version badges */
    if (w->state.step == SHIMMY_STEP_WELCOME) {
        char lbl[320];
        snprintf(lbl, sizeof lbl, "Welcome. Browse for your %s (%s).",
                 (w->state.desc && w->state.desc->media_label) ? w->state.desc->media_label : "Game media",
                 (w->state.desc && w->state.desc->media_filter) ? w->state.desc->media_filter : "*.*");
        wchar_t wlbl[192];
        shimmy_win32_text(lbl, wlbl, 192);
        SetTextColor(hdc, RGB(0x1E, 0x29, 0x3B));
        RECT lr = {cx, BODY_Y - 2, cx + cw, BODY_Y + 20};
        DrawTextW(hdc, wlbl, -1, &lr, DT_LEFT | DT_SINGLELINE);

        bool multi = w->state.desc && w->state.desc->multi_media;
        const char *st = w->state.media_status[0] ? w->state.media_status
                                                  : (multi ? "Add original game media to continue."
                                                           : "Select original game media to continue.");
        wchar_t wst[256];
        shimmy_win32_text(st, wst, 256);
        bool failed = multi ? w->state.media_error : (!w->state.media_valid && w->state.media_path[0]);
        SetTextColor(hdc, failed ? RGB(0x99, 0x1B, 0x1B)
                                 : (w->state.media_valid ? RGB(0x14, 0x53, 0x2D) : RGB(0x47, 0x55, 0x69)));
        int st_y = multi ? MEDIA_LIST_Y + MEDIA_LIST_H + 14 : BODY_Y + 84;
        RECT str = {cx, st_y, cx + cw, st_y + 40};
        DrawTextW(hdc, wst, -1, &str, DT_LEFT | DT_WORDBREAK);
        if (w->state.in_place) {
            char where[SHIMMY_PATH_MAX + 32];
            wchar_t wwhere[SHIMMY_PATH_MAX + 32];
            snprintf(where, sizeof where, "Extracts into: %s", w->state.install_dir);
            shimmy_win32_text(where, wwhere, (int)(sizeof wwhere / sizeof wwhere[0]));
            SetTextColor(hdc, RGB(0x47, 0x55, 0x69));
            RECT wr2 = {cx, st_y + 56, cx + cw, st_y + 96};
            DrawTextW(hdc, wwhere, -1, &wr2, DT_LEFT | DT_WORDBREAK);
        }
    } else if (w->state.step == SHIMMY_STEP_OPTIONS) {
        SetTextColor(hdc, RGB(0x1E, 0x29, 0x3B));
        RECT lr = {cx, BODY_Y - 2, cx + cw, BODY_Y + 20};
        DrawTextW(hdc, L"Install folder", -1, &lr, DT_LEFT | DT_SINGLELINE);

        RECT badge = {cx, BODY_Y + 74, cx + cw, BODY_Y + 122};
        draw_version_badge_gdi(hdc, w, badge);
    } else if (w->state.step == SHIMMY_STEP_PARSING) {
        char head[160];
        snprintf(head, sizeof head, "Reading %u ROM%s or disc%s.", (unsigned)shimmy_wizard_rom_count(&w->state),
                 shimmy_wizard_rom_count(&w->state) == 1 ? "" : "s", shimmy_wizard_rom_count(&w->state) == 1 ? "" : "s");
        wchar_t whead2[160];
        shimmy_win32_text(head, whead2, 160);
        SetTextColor(hdc, RGB(0x1E, 0x29, 0x3B));
        RECT lr = {cx, BODY_Y - 2, cx + cw, BODY_Y + 20};
        DrawTextW(hdc, whead2, -1, &lr, DT_LEFT | DT_SINGLELINE);
    } else if (w->state.step == SHIMMY_STEP_INSTALL) {
        wchar_t wstage[256];
        shimmy_win32_text(w->state.progress_stage[0] ? w->state.progress_stage : "Installing...", wstage, 256);
        SetTextColor(hdc, RGB(0x1E, 0x29, 0x3B));
        RECT sr = {cx, BODY_Y + 16, cx + cw, BODY_Y + 42};
        DrawTextW(hdc, wstage, -1, &sr, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
    } else if (w->state.step == SHIMMY_STEP_COMPLETE) {
        /* Success is one plain sentence. The launch checkbox and the badge controls sit under it. */
        char fmsg[SHIMMY_PATH_MAX + 256];
        if (shimmy_wizard_success_text(&w->state, fmsg, sizeof fmsg)) {
            SetTextColor(hdc, RGB(0x0F, 0x17, 0x2A));
            SelectObject(hdc, w->font_message);
        } else {
            snprintf(fmsg, sizeof fmsg, "Installation did not complete.\n%s",
                     w->state.error_message[0] ? w->state.error_message : "Unknown error.");
            SetTextColor(hdc, RGB(0x99, 0x1B, 0x1B));
            SelectObject(hdc, w->font_bold);
        }
        wchar_t wfmsg[SHIMMY_PATH_MAX + 256];
        shimmy_win32_text(fmsg, wfmsg, (int)(sizeof wfmsg / sizeof wfmsg[0]));
        RECT fr = {cx, BODY_Y - 2, cx + cw, BODY_Y + 74};
        DrawTextW(hdc, wfmsg, -1, &fr, DT_LEFT | DT_WORDBREAK);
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
        w->font_message = CreateFontW(-16, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                      DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                      CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
        w->brush_content = CreateSolidBrush(RGB(0xF8, 0xFA, 0xFC));
        w->has_icon = shimmy_brand_icon_rgba(w->state.desc, false, 48, w->icon);

        RECT rc;
        GetClientRect(hwnd, &rc);
        int cx = SIDEBAR_W + 32;
        int cw = rc.right - SIDEBAR_W - 64;
        int bar_y = rc.bottom - 52;

        w->edit_media = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                        WS_CHILD | ES_AUTOHSCROLL | ES_READONLY,
                                        cx, BODY_Y + 28, cw - 114, 30, hwnd, (HMENU)IDC_EDIT_MEDIA, NULL, NULL);
        w->btn_browse_media = CreateWindowW(L"BUTTON", L"Browse...",
                                            WS_CHILD | BS_PUSHBUTTON,
                                            cx + cw - 104, BODY_Y + 28, 104, 30, hwnd, (HMENU)IDC_BTN_BROWSE_MEDIA,
                                            NULL, NULL);
        w->list_media = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", L"",
                                        WS_CHILD | WS_VSCROLL | LBS_NOINTEGRALHEIGHT | LBS_NOSEL,
                                        cx, MEDIA_LIST_Y, cw - 114, MEDIA_LIST_H, hwnd,
                                        (HMENU)IDC_LIST_MEDIA, NULL, NULL);
        w->btn_clear_media = CreateWindowW(L"BUTTON", L"Clear", WS_CHILD | BS_PUSHBUTTON,
                                           cx + cw - 104, BODY_Y + 66, 104, 30, hwnd, (HMENU)IDC_BTN_CLEAR_MEDIA,
                                           NULL, NULL);

        w->edit_dir = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                      WS_CHILD | ES_AUTOHSCROLL,
                                      cx, BODY_Y + 28, cw - 114, 30, hwnd, (HMENU)IDC_EDIT_DIR, NULL, NULL);
        w->btn_browse_dir = CreateWindowW(L"BUTTON", L"Folder...",
                                          WS_CHILD | BS_PUSHBUTTON,
                                          cx + cw - 104, BODY_Y + 28, 104, 30, hwnd, (HMENU)IDC_BTN_BROWSE_DIR,
                                          NULL, NULL);

        w->chk_desktop = CreateWindowW(L"BUTTON", L"Create Desktop shortcut",
                                       WS_CHILD | BS_AUTOCHECKBOX,
                                       cx, BODY_Y + 144, cw, 24, hwnd, (HMENU)IDC_CHK_DESKTOP, NULL, NULL);
        w->chk_menu = CreateWindowW(L"BUTTON", L"Create Start Menu shortcut",
                                    WS_CHILD | BS_AUTOCHECKBOX,
                                    cx, BODY_Y + 176, cw, 24, hwnd, (HMENU)IDC_CHK_MENU, NULL, NULL);
        w->chk_portable = CreateWindowW(L"BUTTON", L"Install portable mode",
                                        WS_CHILD | BS_AUTOCHECKBOX,
                                        cx, BODY_Y + 208, cw, 24, hwnd, (HMENU)IDC_CHK_PORTABLE, NULL, NULL);

        w->progress_bar = CreateWindowExW(0, PROGRESS_CLASSW, NULL,
                                          WS_CHILD | PBS_SMOOTH,
                                          cx, BODY_Y + 52, cw, 24, hwnd, (HMENU)IDC_PROGRESS_BAR, NULL, NULL);
        SendMessageW(w->progress_bar, PBM_SETRANGE, 0, MAKELPARAM(0, 100));

        /* Parsing: the log textarea over the one overall bar at the bottom of the body. */
        int parse_bar_y = rc.bottom - 68 - 16 - 24;
        int log_y = BODY_Y + 28;
        w->edit_log = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                      WS_CHILD | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY,
                                      cx, log_y, cw, parse_bar_y - 12 - log_y, hwnd, (HMENU)IDC_EDIT_LOG, NULL, NULL);
        w->parse_bar = CreateWindowExW(0, PROGRESS_CLASSW, NULL, WS_CHILD | PBS_SMOOTH,
                                       cx, parse_bar_y, cw, 24, hwnd, (HMENU)IDC_PARSE_BAR, NULL, NULL);
        SendMessageW(w->parse_bar, PBM_SETRANGE, 0, MAKELPARAM(0, 100));

        /* Finish: the success sentence, a line break, this checkbox, then the badge under it. */
        wchar_t launch_lbl[160];
        wchar_t wtitle[128];
        shimmy_win32_text((w->state.desc && w->state.desc->title) ? w->state.desc->title : "Game", wtitle, 128);
        swprintf(launch_lbl, 160, L"Launch %ls now", wtitle);
        w->chk_launch = CreateWindowW(L"BUTTON", launch_lbl,
                                      WS_CHILD | BS_AUTOCHECKBOX,
                                      cx, BODY_Y + SHIMMY_RENDER_FINISH_CHECK_DY + 2, cw, 24, hwnd,
                                      (HMENU)IDC_CHK_LAUNCH, NULL, NULL);
        w->support_link = shimmy_win32_badge_create(hwnd, IDC_SUPPORT_LINK, cx, BODY_Y + SHIMMY_RENDER_FINISH_BADGE_DY);

        w->btn_cancel = CreateWindowW(L"BUTTON", L"Cancel", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                      cx, bar_y, 96, 34, hwnd, (HMENU)IDC_BTN_CANCEL, NULL, NULL);
        w->btn_back = CreateWindowW(L"BUTTON", L"Back", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                    rc.right - 32 - 116 - 12 - 96, bar_y, 96, 34, hwnd, (HMENU)IDC_BTN_BACK, NULL, NULL);
        w->btn_next = CreateWindowW(L"BUTTON", L"Next", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
                                    rc.right - 32 - 116, bar_y, 116, 34, hwnd, (HMENU)IDC_BTN_NEXT, NULL, NULL);

        HWND ctrls[] = {
            w->edit_media, w->btn_browse_media, w->list_media, w->btn_clear_media, w->edit_dir, w->btn_browse_dir,
            w->chk_desktop, w->chk_menu, w->chk_portable, w->chk_launch, w->edit_log,
            w->btn_cancel, w->btn_back, w->btn_next
        };
        for (size_t i = 0; i < sizeof ctrls / sizeof ctrls[0]; ++i)
            SendMessageW(ctrls[i], WM_SETFONT, (WPARAM)w->font_regular, TRUE);

        sync_controls_visibility(w);
        return 0;
    }

    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN:
        if (w) {
            SetBkMode((HDC)wp, TRANSPARENT);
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
        } else if (id == IDC_SUPPORT_LINK && code == BN_CLICKED) {
            shimmy_wizard_open_support_link(&w->state, win32_open_url, w);
        } else if (id == IDC_BTN_CANCEL) {
            if (!w->worker_active)
                DestroyWindow(hwnd);
        } else if (id == IDC_BTN_BACK) {
            if (!w->worker_active && shimmy_wizard_go_back(&w->state))
                sync_controls_visibility(w);
        } else if (id == IDC_BTN_NEXT) {
            if (w->worker_active) {
                /* Parsing and the install hold Next until they end. */
            } else if (w->state.step == SHIMMY_STEP_COMPLETE) {
                if (w->state.install_succeeded && w->state.launch_on_finish)
                    w->launch_after_close = true;
                DestroyWindow(hwnd);
            } else if (shimmy_wizard_go_next(&w->state)) {
                /* Welcome starts Parsing and Install Options starts the install. Both run on a worker. */
                sync_controls_visibility(w);
                if (w->state.step == SHIMMY_STEP_PARSING || w->state.step == SHIMMY_STEP_INSTALL) {
                    start_worker(w);
                    sync_controls_visibility(w);
                }
            }
        }
        return 0;
    }

    case WM_SHIMMY_PROGRESS:
        if (w) {
            AcquireSRWLockExclusive(&w->shown_lock);
            if (w->worker_active && w->has_shown)
                shimmy_wizard_publish(&w->state, &w->shown);
            w->has_shown = false;
            ReleaseSRWLockExclusive(&w->shown_lock);
            if (w->state.step == SHIMMY_STEP_PARSING)
                sync_parse_view(w);
            else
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
            w->has_shown = false;
            shimmy_wizard_publish(&w->state, &w->work);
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
            if (w->font_message) DeleteObject(w->font_message);
            if (w->brush_content) DeleteObject(w->brush_content);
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
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        fprintf(stderr, "cannot register the wizard window\n");
        return 1;
    }

    static Win32Wizard wiz; /* Three wizard states are too much for a small stack. */
    memset(&wiz, 0, sizeof wiz);
    InitializeSRWLock(&wiz.shown_lock);
    shimmy_wizard_init(&wiz.state, desc);

    wchar_t wtitle[160];
    char title_utf8[160];
    snprintf(title_utf8, sizeof title_utf8, "%s %s", shimmy_display_title(desc),
             (desc->first_run_dir && desc->first_run_dir[0]) ? "First Run Setup" : "Setup");
    shimmy_win32_text(title_utf8, wtitle, 160);

    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT wr = {0, 0, WIN_W, WIN_H};
    AdjustWindowRect(&wr, style, FALSE);

    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, wtitle, style,
                                CW_USEDEFAULT, CW_USEDEFAULT,
                                wr.right - wr.left, wr.bottom - wr.top,
                                NULL, NULL, hinst, &wiz);
    if (!hwnd) {
        fprintf(stderr, "cannot create the wizard window\n");
        shimmy_wizard_destroy(&wiz.state);
        return 1;
    }

    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);

    MSG msg;
    int rc = 0;
    BOOL more;
    while ((more = GetMessageW(&msg, NULL, 0, 0)) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (more < 0)
        rc = 1;

    if (rc == 0 && wiz.launch_after_close && !shimmy_wizard_launch_installed_game(&wiz.state)) {
        wchar_t cause[600];
        char text[600];
        snprintf(text, sizeof text, "The game is installed but did not start: %.500s", wiz.state.error_message);
        shimmy_win32_text(text, cause, 600);
        MessageBoxW(NULL, cause, wtitle, MB_OK | MB_ICONERROR);
        rc = 1;
    }

    shimmy_wizard_destroy(&wiz.state);
    return rc;
}

#endif
