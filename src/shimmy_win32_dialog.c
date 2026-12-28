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

#include "shimmy_win32_badge.h"
#include "shimmy_win32_window.h"

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

/** The window and its panes in pixels. */
enum { DLG_W = 860, DLG_H = 560, SIDEBAR_W = 250, FOOTER_H = 68, MARGIN = 32 };

/** The first command id of each group of controls. */
enum { IDC_BUTTON0 = 2001, IDC_CHOICE0 = 2101, IDC_BODY = 2201, IDC_LINK = 2302 };

/** The message the worker thread posts. */
enum { WM_SHIMMY_WORK_DONE = WM_APP + 11 };

/** Font heights in pixels. */
enum { BODY_PX = 14, MONO_PX = 13, TITLE_PX = 22 };

/** The texts of the brand sidebar. */
static const RECT TITLE_BOX = {24, 88, SIDEBAR_W - 16, 118};
static const RECT VERSION_BOX = {24, 124, SIDEBAR_W - 16, 146};
static const RECT CAPTION_BOX = {24, 176, SIDEBAR_W - 16, 200};

/** The heading and the summary of three lines, with the divider under them. */
enum { HEADING_Y = 26, HEADING_BOTTOM = 58, SUMMARY_Y = 64, SUMMARY_PAD = 4, DIVIDER_Y = SUMMARY_Y + 3 * 18 + 12 };

/** The rows of the pane. */
enum { ROWS_DY = 16, CHOICE_H = 26, CHOICE_PITCH = 30, CHOICES_GAP = 8, BODY_GAP = 8 };

/** The status line, as distances from the footer. */
enum { STATUS_TOP = 26, STATUS_BOTTOM = 4 };

/** The buttons of the footer. The width follows the label. */
enum {
    BUTTON_FROM_BOTTOM = 52,
    BUTTON_H = 34,
    BUTTON_GAP = 12,
    BUTTON_MIN_W = 96,
    BUTTON_PAD = 36,
    LETTER_W = 8,
    LINK_GAP = 16
};

static const COLORREF SUMMARY_COLOR = RGB(0x47, 0x55, 0x69);
static const COLORREF STATUS_OK_COLOR = RGB(0x15, 0x80, 0x3D);
static const COLORREF STATUS_ERROR_COLOR = RGB(0xB9, 0x1C, 0x1C);

/** One line of text that ends in an ellipsis when it is too long. */
static const UINT ONE_LINE = DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS;

/** The dialog window: its model, its worker and its controls. */
typedef struct {
    ShimmyDialogModel *m;
    ShimmyDialogHost host;
    HWND hwnd;
    HWND buttons[SHIMMY_DIALOG_MAX_BUTTONS];
    HWND choices[SHIMMY_DIALOG_MAX_CHOICES];
    HWND body;
    HWND link; /* The clickable support badge. */
    HFONT font;
    HFONT font_title;
    HFONT font_mono;
    HBRUSH brush_content;
    HANDLE worker;
    char *shown_body;
    uint8_t icon[SHIMMY_WIN32_ICON_BYTES]; /* The game icon scaled for the sidebar. */
    bool has_icon;
} Win32Dialog;

/** Answers the sidebar width. The plain crash dialog has no brand sidebar. */
static int sidebar_of(const Win32Dialog *d)
{
    return d->m->plain ? 0 : SIDEBAR_W;
}

/** Answers the pane between the sidebar and the right margin, over the footer. */
static RECT pane_of(const Win32Dialog *d)
{
    RECT client;
    GetClientRect(d->hwnd, &client);
    return (RECT){sidebar_of(d) + MARGIN, 0, client.right - MARGIN, client.bottom - FOOTER_H};
}

/** Answers UTF-16 text on the heap that the caller frees. */
static wchar_t *to_wide(const char *text)
{
    int count = MultiByteToWideChar(CP_UTF8, 0, text, -1, NULL, 0);
    wchar_t *wide = count > 0 ? (wchar_t *)malloc((size_t)count * sizeof *wide) : NULL;
    if (wide) {
        MultiByteToWideChar(CP_UTF8, 0, text, -1, wide, count);
    }
    return wide;
}

/** Answers a heap copy of a text with the CRLF line ends the EDIT control wants. */
static wchar_t *body_to_wide(const char *text)
{
    size_t lines = 1;
    for (const char *p = text; *p; ++p) {
        lines += *p == '\n';
    }
    char *crlf = (char *)malloc(strlen(text) + lines + 1);
    if (!crlf) {
        return NULL;
    }
    size_t used = 0;
    char before = '\0';
    for (const char *p = text; *p; ++p) {
        if (*p == '\n' && before != '\r') {
            crlf[used++] = '\r';
        }
        crlf[used++] = *p;
        before = *p;
    }
    crlf[used] = '\0';
    wchar_t *wide = to_wide(crlf);
    free(crlf);
    return wide;
}

/** Answers clipboard memory that holds a text, or NULL. */
static HGLOBAL clipboard_text(const char *text)
{
    int count = MultiByteToWideChar(CP_UTF8, 0, text, -1, NULL, 0);
    HGLOBAL memory = count > 0 ? GlobalAlloc(GMEM_MOVEABLE, (SIZE_T)count * sizeof(wchar_t)) : NULL;
    if (memory) {
        MultiByteToWideChar(CP_UTF8, 0, text, -1, (wchar_t *)GlobalLock(memory), count);
        GlobalUnlock(memory);
    }
    return memory;
}

/** Puts text on the clipboard. */
static bool host_copy(ShimmyDialogHost *host, const char *text)
{
    const Win32Dialog *d = (const Win32Dialog *)host->ctx;
    HGLOBAL memory = clipboard_text(text ? text : "");
    if (!memory) {
        return false;
    }
    bool taken = false;
    if (OpenClipboard(d->hwnd)) {
        EmptyClipboard();
        taken = SetClipboardData(CF_UNICODETEXT, memory) != NULL;
        CloseClipboard();
    }
    if (!taken) {
        GlobalFree(memory); /* The clipboard owns what it took. */
    }
    return taken;
}

/** Opens a folder or a link in the shell. */
static bool host_open(ShimmyDialogHost *host, const char *target)
{
    return shimmy_win32_shell_open(((const Win32Dialog *)host->ctx)->hwnd, target);
}

/** Answers how wide a button is for its label. */
static int button_width(const char *label)
{
    int width = (int)strlen(label ? label : "") * LETTER_W + BUTTON_PAD;
    return width < BUTTON_MIN_W ? BUTTON_MIN_W : width;
}

/** Shows the choices of the model. Answers the first free row under them. */
static int sync_choices(Win32Dialog *d, const RECT *pane, int y)
{
    const ShimmyDialogModel *m = d->m;
    for (size_t i = 0; i < SHIMMY_DIALOG_MAX_CHOICES; ++i) {
        bool shown = i < m->choice_count;
        if (shown) {
            shimmy_win32_set_text(d->choices[i], m->choices[i]);
            shimmy_win32_place(d->choices[i], (RECT){pane->left, y, pane->right, y + CHOICE_H});
            shimmy_win32_check(d->choices[i], (int)i == m->choice);
            EnableWindow(d->choices[i], !m->busy);
            y += CHOICE_PITCH;
        }
        shimmy_win32_show(d->choices[i], shown);
    }
    return m->choice_count ? y + CHOICES_GAP : y;
}

/** Shows the body text. The body buffer can change in place, so the text is compared, never the
 * pointer. Unchanged text is left alone to keep the player's scroll position. */
static void sync_body(Win32Dialog *d, const RECT *pane, int y)
{
    if (d->m->body) {
        shimmy_win32_place(d->body, (RECT){pane->left, y, pane->right, pane->bottom - STATUS_TOP - BODY_GAP});
    }
    shimmy_win32_show(d->body, d->m->body != NULL);

    const char *body = d->m->body ? d->m->body : "";
    if (d->shown_body && strcmp(d->shown_body, body) == 0) {
        return;
    }
    wchar_t *wide = body_to_wide(body);
    if (wide) {
        SetWindowTextW(d->body, wide);
        free(wide);
    }
    free(d->shown_body);
    size_t bytes = strlen(body) + 1;
    d->shown_body = (char *)malloc(bytes);
    if (d->shown_body) {
        memcpy(d->shown_body, body, bytes);
    }
}

/** Places the support badge at the footer left, centered on the button row, or hides it when the
 * model has no link or the buttons leave no room. */
static void sync_link(Win32Dialog *d, const RECT *pane, int buttons_x)
{
    const char *url = d->m->link_url;
    bool room = buttons_x - LINK_GAP - pane->left >= SHIMMY_SUPPORT_BADGE_W;
    bool shown = room && url && url[0];
    if (shown) {
        int y = pane->bottom + FOOTER_H - BUTTON_FROM_BOTTOM + (BUTTON_H - SHIMMY_SUPPORT_BADGE_H) / 2;
        shimmy_win32_place(d->link,
                           (RECT){pane->left, y, pane->left + SHIMMY_SUPPORT_BADGE_W, y + SHIMMY_SUPPORT_BADGE_H});
    }
    shimmy_win32_show(d->link, shown);
}

/** Lays the buttons out from the right margin. Answers where the first one starts. */
static int sync_buttons(Win32Dialog *d, const RECT *pane)
{
    const ShimmyDialogModel *m = d->m;
    int first = m->button_count ? pane->right + BUTTON_GAP : pane->right;
    for (size_t i = 0; i < m->button_count; ++i) {
        first -= button_width(m->buttons[i].label) + BUTTON_GAP;
    }
    int x = first;
    int y = pane->bottom + FOOTER_H - BUTTON_FROM_BOTTOM;
    for (size_t i = 0; i < SHIMMY_DIALOG_MAX_BUTTONS; ++i) {
        bool shown = i < m->button_count;
        if (shown) {
            const ShimmyDialogButton *button = &m->buttons[i];
            int width = button_width(button->label);
            shimmy_win32_set_text(d->buttons[i], button->label);
            shimmy_win32_place(d->buttons[i], (RECT){x, y, x + width, y + BUTTON_H});
            SendMessageW(d->buttons[i], BM_SETSTYLE, button->primary ? BS_DEFPUSHBUTTON : BS_PUSHBUTTON, TRUE);
            EnableWindow(d->buttons[i], button->enabled && !m->busy);
            x += width + BUTTON_GAP;
        }
        shimmy_win32_show(d->buttons[i], shown);
    }
    return first;
}

/** Brings every control in line with the model and repaints. */
static void sync_controls(Win32Dialog *d)
{
    RECT pane = pane_of(d);
    sync_body(d, &pane, sync_choices(d, &pane, DIVIDER_Y + ROWS_DY));
    sync_link(d, &pane, sync_buttons(d, &pane));
    InvalidateRect(d->hwnd, NULL, TRUE);
}

/** Draws the brand sidebar with the caption of the dialog and its divider. */
static void paint_sidebar(HDC hdc, const Win32Dialog *d, int bottom)
{
    ShimmyWin32Brand brand = {.desc = d->m->desc,
                              .icon = d->has_icon ? d->icon : NULL,
                              .font = d->font,
                              .font_title = d->font_title,
                              .area = {0, 0, SIDEBAR_W, bottom},
                              .title = TITLE_BOX,
                              .version = VERSION_BOX};
    shimmy_win32_paint_brand(hdc, &brand);
    shimmy_win32_fill(hdc, (RECT){SIDEBAR_W, 0, SIDEBAR_W + 1, bottom}, SHIMMY_WIN32_DIVIDER);
    if (d->m->caption[0]) {
        ShimmyWin32Ink ink = {d->font, SHIMMY_WIN32_WHITE, DT_LEFT | DT_SINGLELINE};
        shimmy_win32_write(hdc, ink, d->m->caption, CAPTION_BOX);
    }
}

/** Draws the heading, the summary and the status line. */
static void paint_texts(HDC hdc, const Win32Dialog *d, const RECT *pane)
{
    const ShimmyDialogModel *m = d->m;
    shimmy_win32_write(hdc, (ShimmyWin32Ink){d->font_title, SHIMMY_WIN32_HEADING, ONE_LINE}, m->heading,
                       (RECT){pane->left, HEADING_Y, pane->right, HEADING_BOTTOM});
    shimmy_win32_write(hdc, (ShimmyWin32Ink){d->font, SUMMARY_COLOR, DT_LEFT | DT_WORDBREAK}, m->summary,
                       (RECT){pane->left, SUMMARY_Y, pane->right, DIVIDER_Y - SUMMARY_PAD});
    if (m->status[0]) {
        COLORREF color = m->status_is_error ? STATUS_ERROR_COLOR : STATUS_OK_COLOR;
        shimmy_win32_write(hdc, (ShimmyWin32Ink){d->font, color, ONE_LINE}, m->status,
                           (RECT){pane->left, pane->bottom - STATUS_TOP, pane->right, pane->bottom - STATUS_BOTTOM});
    }
}

/** Paints the window. */
static void on_paint(Win32Dialog *d)
{
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(d->hwnd, &ps);
    RECT client;
    GetClientRect(d->hwnd, &client);
    RECT pane = pane_of(d);
    int side = sidebar_of(d);

    shimmy_win32_fill(hdc, (RECT){side, 0, client.right, client.bottom}, SHIMMY_WIN32_PANE);
    shimmy_win32_fill(hdc, (RECT){side, pane.bottom, client.right, pane.bottom + 1}, SHIMMY_WIN32_DIVIDER);
    shimmy_win32_fill(hdc, (RECT){pane.left, DIVIDER_Y, pane.right, DIVIDER_Y + 1}, SHIMMY_WIN32_DIVIDER);
    if (side > 0) {
        paint_sidebar(hdc, d, client.bottom);
    }
    paint_texts(hdc, d, &pane);
    EndPaint(d->hwnd, &ps);
}

/** Runs the work of the model, then reports done. */
static DWORD WINAPI worker_main(LPVOID arg)
{
    Win32Dialog *d = (Win32Dialog *)arg;
    d->m->work(d->m);
    PostMessageW(d->hwnd, WM_SHIMMY_WORK_DONE, 0, 0);
    return 0;
}

/** Takes the end of the work. */
static void finish_work(Win32Dialog *d)
{
    shimmy_win32_join(&d->worker);
    d->m->busy = false;
    if (d->m->work_done) {
        d->m->work_done(d->m);
    }
}

/** Runs the work of the model on a thread, or here when no thread starts. */
static void start_work(Win32Dialog *d)
{
    d->m->busy = true;
    d->worker = CreateThread(NULL, 0, worker_main, d, 0, NULL);
    if (!d->worker) {
        d->m->work(d->m);
        finish_work(d);
    }
}

/** Handles a press of one button. */
static void press(Win32Dialog *d, size_t index)
{
    ShimmyDialogModel *m = d->m;
    bool active = !m->busy && index < m->button_count;
    if (!active || !m->buttons[index].enabled) {
        return;
    }
    ShimmyDialogAfter after = m->on_button ? m->on_button(m, m->buttons[index].id, &d->host) : SHIMMY_DIALOG_CLOSE;
    if (after == SHIMMY_DIALOG_CLOSE) {
        DestroyWindow(d->hwnd);
        return;
    }
    if (after == SHIMMY_DIALOG_RUN_WORK && m->work) {
        start_work(d);
    }
    sync_controls(d);
}

/** Takes a choice of the player. */
static void choose(Win32Dialog *d, int index)
{
    ShimmyDialogModel *m = d->m;
    if (m->busy || index == m->choice) {
        return;
    }
    m->choice = index;
    if (m->on_choice) {
        m->on_choice(m);
    }
    sync_controls(d);
}

/** Tells whether an id is one of a group of controls. */
static bool in_group(int id, int first, int count)
{
    return id >= first && id < first + count;
}

/** Handles what a control reports. */
static void on_command(Win32Dialog *d, int id, int code)
{
    if (in_group(id, IDC_BUTTON0, SHIMMY_DIALOG_MAX_BUTTONS)) {
        press(d, (size_t)(id - IDC_BUTTON0));
    } else if (in_group(id, IDC_CHOICE0, SHIMMY_DIALOG_MAX_CHOICES)) {
        choose(d, id - IDC_CHOICE0);
    } else if (id == IDC_LINK && code == BN_CLICKED) {
        shimmy_dialog_open_link(d->m, &d->host);
        sync_controls(d);
    }
}

/** Makes the fonts, the brand icon and the controls. */
static void on_create(Win32Dialog *d, HWND hwnd)
{
    d->hwnd = hwnd;
    d->font = shimmy_win32_font(BODY_PX, FW_NORMAL);
    d->font_title = shimmy_win32_font(TITLE_PX, FW_SEMIBOLD);
    d->font_mono = CreateFontW(-MONO_PX, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                               CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, L"Consolas");
    d->brush_content = CreateSolidBrush(SHIMMY_WIN32_PANE);
    d->has_icon = !d->m->plain && shimmy_brand_icon_rgba(d->m->desc, true, SHIMMY_WIN32_ICON_SIZE, d->icon);

    for (int i = 0; i < SHIMMY_DIALOG_MAX_BUTTONS; ++i) {
        d->buttons[i] = shimmy_win32_control(hwnd, IDC_BUTTON0 + i, WC_BUTTONW, L"", WS_TABSTOP | BS_PUSHBUTTON);
        SendMessageW(d->buttons[i], WM_SETFONT, (WPARAM)d->font, TRUE);
    }
    for (int i = 0; i < SHIMMY_DIALOG_MAX_CHOICES; ++i) {
        DWORD group = i == 0 ? WS_GROUP : 0;
        d->choices[i] =
            shimmy_win32_control(hwnd, IDC_CHOICE0 + i, WC_BUTTONW, L"", WS_TABSTOP | BS_AUTORADIOBUTTON | group);
        SendMessageW(d->choices[i], WM_SETFONT, (WPARAM)d->font, TRUE);
    }
    const DWORD scrolling = WS_VSCROLL | WS_HSCROLL | ES_AUTOVSCROLL | ES_AUTOHSCROLL;
    d->body = shimmy_win32_control(hwnd, IDC_BODY, L"EDIT", L"", scrolling | ES_MULTILINE | ES_READONLY);
    SendMessageW(d->body, WM_SETFONT, (WPARAM)d->font_mono, TRUE);
    d->link = shimmy_win32_badge_create(hwnd, IDC_LINK, 0, 0);
    sync_controls(d);
}

/** Frees the fonts and the brush, and ends the message loop. */
static void on_destroy(Win32Dialog *d)
{
    DeleteObject(d->font);
    DeleteObject(d->font_title);
    DeleteObject(d->font_mono);
    DeleteObject(d->brush_content);
    PostQuitMessage(0);
}

/** The window procedure. A message before WM_CREATE has no dialog yet. */
static LRESULT CALLBACK dialog_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_CREATE) {
        on_create((Win32Dialog *)shimmy_win32_adopt(hwnd, lp), hwnd);
        return 0;
    }
    Win32Dialog *d = (Win32Dialog *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (!d) {
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    switch (msg) {
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN:
        if ((HWND)lp == d->body) {
            break;
        }
        SetBkMode((HDC)wp, TRANSPARENT);
        return (LRESULT)d->brush_content;
    case WM_COMMAND:
        on_command(d, LOWORD(wp), HIWORD(wp));
        return 0;
    case WM_SHIMMY_WORK_DONE:
        finish_work(d);
        sync_controls(d);
        return 0;
    case WM_PAINT:
        on_paint(d);
        return 0;
    case WM_CLOSE:
        if (!d->m->busy) {
            DestroyWindow(hwnd);
        }
        return 0;
    case WM_DESTROY:
        on_destroy(d);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int shimmy_dialog_run(ShimmyDialogModel *m)
{
    if (!m) {
        return 1;
    }
    INITCOMMONCONTROLSEX icc = {sizeof icc, ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);

    Win32Dialog d;
    memset(&d, 0, sizeof d);
    d.m = m;
    d.host.copy_text = host_copy;
    d.host.open_folder = host_open;
    d.host.open_url = host_open;
    d.host.ctx = &d;

    const char *title = m->window_title[0] ? m->window_title : shimmy_display_title(m->desc);
    ShimmyWin32WindowSpec spec = {L"ShimmyDialogWindow", dialog_wndproc, title, "dialog", DLG_W, DLG_H, &d};
    HWND hwnd = shimmy_win32_open(&spec);
    if (!hwnd) {
        free(d.shown_body);
        return 1;
    }
    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (!IsDialogMessageW(hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    shimmy_win32_join(&d.worker);
    free(d.shown_body);
    return 0;
}

#endif
