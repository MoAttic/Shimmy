/* SPDX-License-Identifier: MIT */
/* The Win32 window of the setup wizard: native controls on a light pane beside the brand sidebar. */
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
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>

#include "shimmy_win32_badge.h"
#include "shimmy_win32_window.h"
#include "shimmy_wizard_internal.h"
#include "shimmy_format.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/** The window and its panes in pixels. */
enum { WIN_W = 860, WIN_H = 560, SIDEBAR_W = 250, FOOTER_H = 68, MARGIN = 32 };

/** The command ids of the controls. */
enum {
    IDC_BTN_CANCEL = 1001,
    IDC_BTN_BACK,
    IDC_BTN_NEXT,
    IDC_EDIT_DIR,
    IDC_BTN_BROWSE_DIR,
    IDC_CHK_DESKTOP,
    IDC_CHK_MENU,
    IDC_CHK_PORTABLE,
    IDC_CHK_LAUNCH,
    IDC_PROGRESS_BAR,
    IDC_SUPPORT_LINK
};

/** The messages the worker thread posts. */
enum { WM_SHIMMY_PROGRESS = WM_APP + 1, WM_SHIMMY_DONE };

/** Font heights in pixels. */
enum { BODY_PX = 14, MESSAGE_PX = 16, TITLE_PX = 22 };

/** The brand title and version in the sidebar. */
static const RECT TITLE_BOX = {24, 90, SIDEBAR_W - 20, 120};
static const RECT VERSION_BOX = {24, 122, SIDEBAR_W - 20, 146};

/** The step rail: one numbered dot and one name for each step. */
enum { RAIL_X = 24, RAIL_Y = 176, RAIL_DOT = 24, RAIL_PITCH = 46, RAIL_NAME_X = 58, RAIL_NAME_DY = 2, RAIL_RIGHT = 14 };

/** The title of the step over the divider. The body starts under it, as on Linux. */
enum { HEADING_Y = 28, HEADING_BOTTOM = 58, BODY_Y = SHIMMY_RENDER_BODY_Y };

/** Rows of the step bodies, as distances from the body top. A native text starts 2 pixels higher. */
enum {
    TEXT_DY = -2,
    WELCOME_BOTTOM = 58,
    LABEL_BOTTOM = 20,
    DIR_DY = 28,
    DIR_H = 30,
    BROWSE_W = 104,
    BROWSE_GAP = 10,
    VERSION_DY = 74,
    VERSION_BOTTOM = 122,
    DESKTOP_DY = 144,
    MENU_DY = 176,
    PORTABLE_DY = 208,
    CHECK_H = 24,
    STAGE_DY = 16,
    STAGE_BOTTOM = 42,
    PROGRESS_DY = 52,
    PROGRESS_H = 24,
    RESULT_BOTTOM = 74
};

/** The buttons of the footer. */
enum { BUTTON_FROM_BOTTOM = 52, BUTTON_H = 34, BUTTON_W = 96, NEXT_W = 116, BUTTON_GAP = 12 };

/** The version banner of the options step. */
enum {
    BANNER_CORNER = 10,
    BANNER_DOT_X = 14,
    BANNER_DOT_Y = 17,
    BANNER_DOT = 12,
    BANNER_TEXT_X = 36,
    BANNER_RIGHT = 12,
    BANNER_LINE_1 = 6,
    BANNER_LINE_2 = 25,
    BANNER_BOTTOM = 3
};

/** Buffer sizes in bytes. The messages hold a whole path and the words around it. */
enum {
    LABEL_BYTES = 160,
    WHAT_BYTES = 128,
    VERSIONS_BYTES = 280,
    WELCOME_BYTES = 320,
    CAUSE_BYTES = 600,
    NUMBER_BYTES = 12,
    RESULT_BYTES = SHIMMY_PATH_MAX + 256
};

/** The full progress bar. */
enum { PERCENT_MAX = 100 };

static const COLORREF TEXT_COLOR = RGB(0x1E, 0x29, 0x3B);
static const COLORREF ERROR_COLOR = RGB(0x99, 0x1B, 0x1B);
static const COLORREF RAIL_DONE = RGB(0x16, 0xA3, 0x4A);
static const COLORREF RAIL_AHEAD = RGB(0x26, 0x2E, 0x40);
static const COLORREF RAIL_AHEAD_NUMBER = RGB(0x94, 0xA3, 0xB8);
static const COLORREF RAIL_DONE_NAME = RGB(0xCB, 0xD5, 0xE1);
static const COLORREF RAIL_AHEAD_NAME = RGB(0x64, 0x74, 0x8B);

/** One line of text that ends in an ellipsis when it is too long. */
static const UINT ONE_LINE = DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS;

/** The colors of the version banner in one tone. */
typedef struct {
    COLORREF fill;
    COLORREF border;
    COLORREF dot;
    COLORREF text;
} BannerColors;

static const BannerColors BANNER_NEUTRAL = {RGB(0xEE, 0xF2, 0xF6), RGB(0xCB, 0xD5, 0xE1), RGB(0x64, 0x74, 0x8B),
                                            RGB(0x33, 0x41, 0x55)};
static const BannerColors BANNER_POSITIVE = {RGB(0xE7, 0xF7, 0xEE), RGB(0x86, 0xEF, 0xAC), RGB(0x16, 0xA3, 0x4A),
                                             RGB(0x14, 0x53, 0x2D)};
static const BannerColors BANNER_WARNING = {RGB(0xFE, 0xF3, 0xC7), RGB(0xFC, 0xD3, 0x4D), RGB(0xD9, 0x77, 0x06),
                                            RGB(0x78, 0x35, 0x0F)};

/** The wizard window: its state, its worker and its controls. */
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
    HWND edit_dir;
    HWND btn_browse_dir;
    HWND chk_desktop;
    HWND chk_menu;
    HWND chk_portable;
    HWND chk_launch;
    HWND progress_bar;
    HWND support_link; /* The clickable support badge. */
    uint8_t icon[SHIMMY_WIN32_ICON_BYTES]; /* The descriptor icon scaled for the sidebar. */
    bool has_icon;

    HANDLE worker_thread;
    bool worker_active;
    bool launch_after_close;
} Win32Wizard;

/** Writes UTF-16 text as UTF-8. Text that does not fit leaves dst empty. */
static void wide_to_utf8(const wchar_t *src, char *dst, int cap)
{
    if (WideCharToMultiByte(CP_UTF8, 0, src, -1, dst, cap, NULL, NULL) <= 0) {
        dst[0] = '\0';
    }
}

/** Runs on the worker thread. Keeps a copy of its progress for the window. */
static void on_worker_progress(int percent, const char *stage, void *userdata)
{
    Win32Wizard *w = (Win32Wizard *)userdata;
    (void)stage;
    AcquireSRWLockExclusive(&w->shown_lock);
    w->shown = w->work;
    w->has_shown = true;
    ReleaseSRWLockExclusive(&w->shown_lock);
    PostMessageW(w->hwnd, WM_SHIMMY_PROGRESS, (WPARAM)percent, 0);
}

/** Runs the install, then reports done. */
static DWORD WINAPI worker_main(LPVOID param)
{
    Win32Wizard *w = (Win32Wizard *)param;
    shimmy_wizard_execute_install(&w->work, on_worker_progress, w);
    PostMessageW(w->hwnd, WM_SHIMMY_DONE, 0, 0);
    return 0;
}

/** Starts the install on a thread of its own. */
static void start_worker(Win32Wizard *w)
{
    if (w->worker_active) {
        return;
    }
    w->worker_active = true;
    w->work = w->state;
    w->has_shown = false;
    w->worker_thread = CreateThread(NULL, 0, worker_main, w, 0, NULL);
    if (!w->worker_thread) {
        /* Without a thread the job runs here and its last message ends it. */
        worker_main(w);
    }
}

/** Opens a link for the wizard. */
static bool open_url(const char *url, void *ctx)
{
    return shimmy_win32_shell_open(((Win32Wizard *)ctx)->hwnd, url);
}

/** Shows the controls of the options step and sets them from the state. */
static void sync_options(Win32Wizard *w)
{
    const ShimmyWizardState *state = &w->state;
    bool shown = state->step == SHIMMY_STEP_OPTIONS;
    HWND controls[] = {w->edit_dir, w->btn_browse_dir, w->chk_desktop, w->chk_menu, w->chk_portable};
    for (size_t i = 0; i < sizeof controls / sizeof controls[0]; ++i) {
        shimmy_win32_show(controls[i], shown);
    }
    bool shortcuts = !state->portable_mode;
    EnableWindow(w->chk_desktop, shortcuts);
    EnableWindow(w->chk_menu, shortcuts);
    shimmy_win32_check(w->chk_portable, state->portable_mode);
    shimmy_win32_check(w->chk_desktop, shortcuts && state->create_desktop_shortcut);
    shimmy_win32_check(w->chk_menu, shortcuts && state->create_menu_shortcut);
    shimmy_win32_set_text(w->edit_dir, state->install_dir);
}

/** Enables the footer buttons and names the Next button. */
static void sync_buttons(Win32Wizard *w)
{
    bool idle = !w->worker_active;
    EnableWindow(w->btn_cancel, idle);
    EnableWindow(w->btn_back, idle && shimmy_wizard_can_go_back(&w->state));
    EnableWindow(w->btn_next, idle && shimmy_wizard_can_go_next(&w->state));
    shimmy_win32_set_text(w->btn_next, shimmy_wizard_next_label(&w->state));
}

/** Brings every control in line with the state and repaints. */
static void sync_controls(Win32Wizard *w)
{
    const ShimmyWizardState *state = &w->state;
    sync_options(w);

    bool installing = state->step == SHIMMY_STEP_INSTALL;
    shimmy_win32_show(w->progress_bar, installing);
    if (installing) {
        SendMessageW(w->progress_bar, PBM_SETPOS, (WPARAM)state->progress_percent, 0);
    }

    shimmy_win32_show(w->chk_launch, state->step == SHIMMY_STEP_COMPLETE && state->install_succeeded);
    shimmy_win32_check(w->chk_launch, state->launch_on_finish);
    /* The badge stands under the launch checkbox only after a successful install. */
    shimmy_win32_show(w->support_link, shimmy_wizard_support_link(state) != NULL);

    sync_buttons(w);
    InvalidateRect(w->hwnd, NULL, TRUE);
}

/** Lets the player pick the install folder. */
static void browse_for_folder(Win32Wizard *w)
{
    BROWSEINFOW bi;
    memset(&bi, 0, sizeof bi);
    bi.hwndOwner = w->hwnd;
    bi.lpszTitle = L"Choose Install Folder";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_EDITBOX;

    PIDLIST_ABSOLUTE picked = SHBrowseForFolderW(&bi);
    if (!picked) {
        return;
    }
    wchar_t wide[MAX_PATH];
    if (SHGetPathFromIDListW(picked, wide)) {
        char path[SHIMMY_PATH_MAX];
        wide_to_utf8(wide, path, sizeof path);
        shimmy_wizard_set_destination(&w->state, path);
        sync_controls(w);
    }
    CoTaskMemFree(picked);
}

/** Answers the colors of the version banner. */
static const BannerColors *banner_colors(const Win32Wizard *w)
{
    switch (w->state.version_summary.tone) {
    case SHIMMY_TONE_POSITIVE:
        return &BANNER_POSITIVE;
    case SHIMMY_TONE_WARNING:
        return &BANNER_WARNING;
    default:
        return &BANNER_NEUTRAL;
    }
}

/** Draws the banner that says what the install does to the installed version. */
static void paint_version_banner(HDC hdc, const Win32Wizard *w, RECT r)
{
    const BannerColors *colors = banner_colors(w);
    shimmy_win32_round_box(hdc, r, BANNER_CORNER, colors->fill, colors->border);
    RECT dot = {r.left + BANNER_DOT_X, r.top + BANNER_DOT_Y, r.left + BANNER_DOT_X + BANNER_DOT,
                r.top + BANNER_DOT_Y + BANNER_DOT};
    shimmy_win32_dot(hdc, dot, colors->dot);

    char what[WHAT_BYTES];
    char versions[VERSIONS_BYTES];
    shimmy_wizard_version_lines(&w->state, what, sizeof what, versions, sizeof versions);
    RECT first = {r.left + BANNER_TEXT_X, r.top + BANNER_LINE_1, r.right - BANNER_RIGHT, r.top + BANNER_LINE_2};
    RECT second = {r.left + BANNER_TEXT_X, r.top + BANNER_LINE_2, r.right - BANNER_RIGHT, r.bottom - BANNER_BOTTOM};
    shimmy_win32_write(hdc, (ShimmyWin32Ink){w->font_bold, colors->text, ONE_LINE}, what, first);
    shimmy_win32_write(hdc, (ShimmyWin32Ink){w->font_regular, colors->text, ONE_LINE}, versions, second);
}

/** How one step of the rail looks. */
typedef struct {
    COLORREF dot;
    COLORREF number;
    COLORREF name;
    HFONT font;
} RailLook;

/** Answers the look of a step: the current one, a finished one or one that is still ahead. */
static RailLook rail_look(const Win32Wizard *w, ShimmyWizardStep step)
{
    const ShimmyWizardState *state = &w->state;
    if (step == state->step) {
        return (RailLook){shimmy_win32_accent(state->desc), SHIMMY_WIN32_WHITE, SHIMMY_WIN32_WHITE, w->font_bold};
    }
    if (step < state->step) {
        return (RailLook){RAIL_DONE, SHIMMY_WIN32_WHITE, RAIL_DONE_NAME, w->font_regular};
    }
    return (RailLook){RAIL_AHEAD, RAIL_AHEAD_NUMBER, RAIL_AHEAD_NAME, w->font_regular};
}

/** Draws the vertical step rail. */
static void paint_rail(HDC hdc, const Win32Wizard *w)
{
    for (int i = 0; i < (int)SHIMMY_STEP_COUNT; ++i) {
        ShimmyWizardStep step = (ShimmyWizardStep)i;
        RailLook look = rail_look(w, step);
        int y = RAIL_Y + i * RAIL_PITCH;
        RECT dot = {RAIL_X, y, RAIL_X + RAIL_DOT, y + RAIL_DOT};
        shimmy_win32_dot(hdc, dot, look.dot);

        char number[NUMBER_BYTES];
        shimmy_format_clip(number, sizeof number, "%d", i + 1);
        ShimmyWin32Ink digit = {w->font_bold, look.number, DT_CENTER | DT_VCENTER | DT_SINGLELINE};
        shimmy_win32_write(hdc, digit, number, dot);

        RECT name = {RAIL_NAME_X, y + RAIL_NAME_DY, SIDEBAR_W - RAIL_RIGHT, y + RAIL_DOT};
        shimmy_win32_write(hdc, (ShimmyWin32Ink){look.font, look.name, ONE_LINE}, shimmy_wizard_step_title(step), name);
    }
}

/** Answers a box of the step body that is as wide as the pane. */
static RECT body_box(const RECT *pane, int top, int bottom)
{
    return (RECT){pane->left, BODY_Y + top, pane->right, BODY_Y + bottom};
}

/** Draws the result: one plain sentence, or the cause of a failure. The launch checkbox and the badge
 * stand under it. */
static void paint_result(HDC hdc, const Win32Wizard *w, const RECT *pane)
{
    char message[RESULT_BYTES];
    ShimmyWin32Ink ink = {w->font_message, SHIMMY_WIN32_HEADING, DT_LEFT | DT_WORDBREAK};
    if (!shimmy_wizard_success_text(&w->state, message, sizeof message)) {
        const char *cause = w->state.error_message[0] ? w->state.error_message : "Unknown error.";
        shimmy_format_clip(message, sizeof message, "Installation did not complete.\n%s", cause);
        ink.font = w->font_bold;
        ink.color = ERROR_COLOR;
    }
    shimmy_win32_write(hdc, ink, message, body_box(pane, TEXT_DY, RESULT_BOTTOM));
}

/** Draws the body of the current step. */
static void paint_step(HDC hdc, const Win32Wizard *w, const RECT *pane)
{
    ShimmyWin32Ink ink = {w->font_regular, TEXT_COLOR, ONE_LINE};
    char welcome[WELCOME_BYTES];
    switch (w->state.step) {
    case SHIMMY_STEP_WELCOME:
        ink.format = DT_LEFT | DT_WORDBREAK;
        shimmy_wizard_welcome_text(&w->state, welcome, sizeof welcome);
        shimmy_win32_write(hdc, ink, welcome, body_box(pane, TEXT_DY, WELCOME_BOTTOM));
        break;
    case SHIMMY_STEP_OPTIONS:
        shimmy_win32_write(hdc, ink, "Install folder", body_box(pane, TEXT_DY, LABEL_BOTTOM));
        paint_version_banner(hdc, w, body_box(pane, VERSION_DY, VERSION_BOTTOM));
        break;
    case SHIMMY_STEP_INSTALL:
        shimmy_win32_write(hdc, ink, w->state.progress_stage[0] ? w->state.progress_stage : "Installing...",
                           body_box(pane, STAGE_DY, STAGE_BOTTOM));
        break;
    case SHIMMY_STEP_COMPLETE:
        paint_result(hdc, w, pane);
        break;
    default:
        break;
    }
}

/** Paints the sidebar, the pane and the current step. */
static void on_paint(Win32Wizard *w)
{
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(w->hwnd, &ps);
    RECT client;
    GetClientRect(w->hwnd, &client);

    shimmy_win32_fill(hdc, (RECT){SIDEBAR_W, 0, client.right, client.bottom}, SHIMMY_WIN32_PANE);
    ShimmyWin32Brand brand = {.desc = w->state.desc,
                              .icon = w->has_icon ? w->icon : NULL,
                              .font = w->font_regular,
                              .font_title = w->font_title,
                              .area = {0, 0, SIDEBAR_W, client.bottom},
                              .title = TITLE_BOX,
                              .version = VERSION_BOX};
    shimmy_win32_paint_brand(hdc, &brand);
    paint_rail(hdc, w);

    int footer = client.bottom - FOOTER_H;
    RECT pane = {SIDEBAR_W + MARGIN, 0, client.right - MARGIN, footer};
    RECT dividers[] = {
        {SIDEBAR_W, 0, SIDEBAR_W + 1, client.bottom},
        {SIDEBAR_W, footer, client.right, footer + 1},
        {pane.left, SHIMMY_RENDER_HEADER_DIVIDER_Y, pane.right, SHIMMY_RENDER_HEADER_DIVIDER_Y + 1},
    };
    for (size_t i = 0; i < sizeof dividers / sizeof dividers[0]; ++i) {
        shimmy_win32_fill(hdc, dividers[i], SHIMMY_WIN32_DIVIDER);
    }

    /* The step title alone, no subtitle. */
    ShimmyWin32Ink heading = {w->font_title, SHIMMY_WIN32_HEADING, DT_LEFT | DT_SINGLELINE};
    shimmy_win32_write(hdc, heading, shimmy_wizard_step_title(w->state.step),
                       (RECT){pane.left, HEADING_Y, pane.right, HEADING_BOTTOM});
    paint_step(hdc, w, &pane);
    EndPaint(w->hwnd, &ps);
}

/** Creates the controls of the step bodies. */
static void create_step_controls(Win32Wizard *w, const RECT *pane)
{
    HWND hwnd = w->hwnd;
    const DWORD check = BS_AUTOCHECKBOX;
    w->edit_dir = shimmy_win32_control(hwnd, IDC_EDIT_DIR, L"EDIT", L"", ES_AUTOHSCROLL);
    w->btn_browse_dir = shimmy_win32_control(hwnd, IDC_BTN_BROWSE_DIR, WC_BUTTONW, L"Folder...", BS_PUSHBUTTON);
    w->chk_desktop = shimmy_win32_control(hwnd, IDC_CHK_DESKTOP, WC_BUTTONW, L"Create Desktop shortcut", check);
    w->chk_menu = shimmy_win32_control(hwnd, IDC_CHK_MENU, WC_BUTTONW, L"Create Start Menu shortcut", check);
    w->chk_portable = shimmy_win32_control(hwnd, IDC_CHK_PORTABLE, WC_BUTTONW, L"Install portable mode", check);
    w->chk_launch = shimmy_win32_control(hwnd, IDC_CHK_LAUNCH, WC_BUTTONW, L"", check);
    w->progress_bar = shimmy_win32_control(hwnd, IDC_PROGRESS_BAR, PROGRESS_CLASSW, L"", PBS_SMOOTH);
    SendMessageW(w->progress_bar, PBM_SETRANGE, 0, MAKELPARAM(0, PERCENT_MAX));

    char launch[LABEL_BYTES];
    const ShimmyGameDescriptor *desc = w->state.desc;
    shimmy_format_clip(launch, sizeof launch, "Launch %s now", desc && desc->title ? desc->title : "Game");
    shimmy_win32_set_text(w->chk_launch, launch);

    int browse_x = pane->right - BROWSE_W;
    RECT dir = {pane->left, BODY_Y + DIR_DY, browse_x - BROWSE_GAP, BODY_Y + DIR_DY + DIR_H};
    shimmy_win32_place(w->edit_dir, dir);
    shimmy_win32_place(w->btn_browse_dir, (RECT){browse_x, dir.top, pane->right, dir.bottom});
    shimmy_win32_place(w->chk_desktop, body_box(pane, DESKTOP_DY, DESKTOP_DY + CHECK_H));
    shimmy_win32_place(w->chk_menu, body_box(pane, MENU_DY, MENU_DY + CHECK_H));
    shimmy_win32_place(w->chk_portable, body_box(pane, PORTABLE_DY, PORTABLE_DY + CHECK_H));
    shimmy_win32_place(w->progress_bar, body_box(pane, PROGRESS_DY, PROGRESS_DY + PROGRESS_H));
    int launch_y = SHIMMY_RENDER_FINISH_CHECK_DY - TEXT_DY;
    shimmy_win32_place(w->chk_launch, body_box(pane, launch_y, launch_y + CHECK_H));
    w->support_link = shimmy_win32_badge_create(hwnd, IDC_SUPPORT_LINK, pane->left,
                                                BODY_Y + SHIMMY_RENDER_FINISH_BADGE_DY);
}

/** Creates the footer buttons: Cancel at the left, Back and Next at the right. */
static void create_buttons(Win32Wizard *w, const RECT *pane)
{
    const DWORD push = WS_VISIBLE | BS_PUSHBUTTON;
    w->btn_cancel = shimmy_win32_control(w->hwnd, IDC_BTN_CANCEL, WC_BUTTONW, L"Cancel", push);
    w->btn_back = shimmy_win32_control(w->hwnd, IDC_BTN_BACK, WC_BUTTONW, L"Back", push);
    w->btn_next = shimmy_win32_control(w->hwnd, IDC_BTN_NEXT, WC_BUTTONW, L"Next", WS_VISIBLE | BS_DEFPUSHBUTTON);

    int top = pane->bottom - BUTTON_FROM_BOTTOM;
    int next_x = pane->right - NEXT_W;
    int back_x = next_x - BUTTON_GAP - BUTTON_W;
    shimmy_win32_place(w->btn_cancel, (RECT){pane->left, top, pane->left + BUTTON_W, top + BUTTON_H});
    shimmy_win32_place(w->btn_back, (RECT){back_x, top, back_x + BUTTON_W, top + BUTTON_H});
    shimmy_win32_place(w->btn_next, (RECT){next_x, top, pane->right, top + BUTTON_H});
}

/** Makes the fonts, the brand icon and the controls. */
static void on_create(Win32Wizard *w, HWND hwnd)
{
    w->hwnd = hwnd;
    w->font_regular = shimmy_win32_font(BODY_PX, FW_NORMAL);
    w->font_bold = shimmy_win32_font(BODY_PX, FW_SEMIBOLD);
    w->font_title = shimmy_win32_font(TITLE_PX, FW_SEMIBOLD);
    w->font_message = shimmy_win32_font(MESSAGE_PX, FW_NORMAL);
    w->brush_content = CreateSolidBrush(SHIMMY_WIN32_PANE);
    w->has_icon = shimmy_brand_icon_rgba(w->state.desc, false, SHIMMY_WIN32_ICON_SIZE, w->icon);

    RECT client;
    GetClientRect(hwnd, &client);
    RECT pane = {SIDEBAR_W + MARGIN, 0, client.right - MARGIN, client.bottom};
    create_step_controls(w, &pane);
    create_buttons(w, &pane);

    HWND controls[] = {w->edit_dir,   w->btn_browse_dir, w->chk_desktop, w->chk_menu, w->chk_portable,
                       w->chk_launch, w->btn_cancel,     w->btn_back,    w->btn_next};
    for (size_t i = 0; i < sizeof controls / sizeof controls[0]; ++i) {
        SendMessageW(controls[i], WM_SETFONT, (WPARAM)w->font_regular, TRUE);
    }
    sync_controls(w);
}

/** Takes the folder the player typed. */
static void on_dir_changed(Win32Wizard *w)
{
    wchar_t wide[SHIMMY_PATH_MAX];
    GetWindowTextW(w->edit_dir, wide, SHIMMY_PATH_MAX);
    char path[SHIMMY_PATH_MAX];
    wide_to_utf8(wide, path, sizeof path);
    shimmy_wizard_set_destination(&w->state, path);
    EnableWindow(w->btn_next, shimmy_wizard_can_go_next(&w->state));
    InvalidateRect(w->hwnd, NULL, FALSE);
}

/** Moves to the next step, starts the install or closes the finished wizard. */
static void on_next(Win32Wizard *w)
{
    if (w->state.step == SHIMMY_STEP_COMPLETE) {
        w->launch_after_close = w->state.install_succeeded && w->state.launch_on_finish;
        DestroyWindow(w->hwnd);
        return;
    }
    if (!shimmy_wizard_go_next(&w->state)) {
        return;
    }
    if (w->state.step == SHIMMY_STEP_INSTALL) {
        start_worker(w);
    }
    sync_controls(w);
}

/** Handles a footer button. The install holds all three until it ends. */
static void on_footer_button(Win32Wizard *w, int id)
{
    if (w->worker_active) {
        return;
    }
    if (id == IDC_BTN_CANCEL) {
        DestroyWindow(w->hwnd);
    } else if (id == IDC_BTN_NEXT) {
        on_next(w);
    } else if (shimmy_wizard_go_back(&w->state)) {
        sync_controls(w);
    }
}

/** Tells whether a checkbox has its mark. */
static bool is_checked(HWND control)
{
    return SendMessageW(control, BM_GETCHECK, 0, 0) == BST_CHECKED;
}

/** Handles what a control reports. */
static void on_command(Win32Wizard *w, int id, int code)
{
    switch (id) {
    case IDC_BTN_BROWSE_DIR:
        browse_for_folder(w);
        break;
    case IDC_EDIT_DIR:
        if (code == EN_CHANGE) {
            on_dir_changed(w);
        }
        break;
    case IDC_CHK_PORTABLE:
        w->state.portable_mode = is_checked(w->chk_portable);
        sync_controls(w);
        break;
    case IDC_CHK_DESKTOP:
        w->state.create_desktop_shortcut = is_checked(w->chk_desktop);
        break;
    case IDC_CHK_MENU:
        w->state.create_menu_shortcut = is_checked(w->chk_menu);
        break;
    case IDC_CHK_LAUNCH:
        w->state.launch_on_finish = is_checked(w->chk_launch);
        break;
    case IDC_SUPPORT_LINK:
        if (code == BN_CLICKED) {
            shimmy_wizard_open_support_link(&w->state, open_url, w);
        }
        break;
    case IDC_BTN_CANCEL:
    case IDC_BTN_BACK:
    case IDC_BTN_NEXT:
        on_footer_button(w, id);
        break;
    default:
        break;
    }
}

/** Shows the progress the worker kept. */
static void on_progress(Win32Wizard *w, WPARAM percent)
{
    AcquireSRWLockExclusive(&w->shown_lock);
    if (w->worker_active && w->has_shown) {
        shimmy_wizard_publish(&w->state, &w->shown);
    }
    w->has_shown = false;
    ReleaseSRWLockExclusive(&w->shown_lock);
    SendMessageW(w->progress_bar, PBM_SETPOS, percent, 0);
    InvalidateRect(w->hwnd, NULL, FALSE);
}

/** Takes the result of the finished worker. */
static void on_done(Win32Wizard *w)
{
    shimmy_win32_join(&w->worker_thread);
    w->worker_active = false;
    w->has_shown = false;
    shimmy_wizard_publish(&w->state, &w->work);
    sync_controls(w);
}

/** Frees the fonts and the brush, and ends the message loop. */
static void on_destroy(Win32Wizard *w)
{
    HGDIOBJ made[] = {w->font_regular, w->font_bold, w->font_title, w->font_message, w->brush_content};
    for (size_t i = 0; i < sizeof made / sizeof made[0]; ++i) {
        if (made[i]) {
            DeleteObject(made[i]);
        }
    }
    PostQuitMessage(0);
}

/** The window procedure. A message before WM_CREATE has no wizard yet. */
static LRESULT CALLBACK wizard_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_CREATE) {
        on_create((Win32Wizard *)shimmy_win32_adopt(hwnd, lp), hwnd);
        return 0;
    }
    Win32Wizard *w = (Win32Wizard *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (!w) {
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    switch (msg) {
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN:
        SetBkMode((HDC)wp, TRANSPARENT);
        return (LRESULT)w->brush_content;
    case WM_COMMAND:
        on_command(w, LOWORD(wp), HIWORD(wp));
        return 0;
    case WM_SHIMMY_PROGRESS:
        on_progress(w, wp);
        return 0;
    case WM_SHIMMY_DONE:
        on_done(w);
        return 0;
    case WM_PAINT:
        on_paint(w);
        return 0;
    case WM_CLOSE:
        if (!w->worker_active) {
            DestroyWindow(hwnd);
        }
        return 0;
    case WM_DESTROY:
        on_destroy(w);
        return 0;
    default:
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

/** Delivers messages until the window closes. Answers false when the queue fails. */
static bool run_messages(void)
{
    MSG msg;
    BOOL more;
    while ((more = GetMessageW(&msg, NULL, 0, 0)) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return more == 0;
}

/** Starts the installed game. A failure is shown to the player. */
static bool launch_game(Win32Wizard *w, const char *title)
{
    if (shimmy_wizard_launch_installed_game(&w->state)) {
        return true;
    }
    char text[CAUSE_BYTES];
    shimmy_format_clip(text, sizeof text, "The game is installed but did not start: %.500s", w->state.error_message);
    wchar_t cause[CAUSE_BYTES];
    wchar_t caption[LABEL_BYTES];
    shimmy_win32_text(text, cause, CAUSE_BYTES);
    shimmy_win32_text(title, caption, LABEL_BYTES);
    MessageBoxW(NULL, cause, caption, MB_OK | MB_ICONERROR);
    return false;
}

int shimmy_run_gui(const ShimmyGameDescriptor *desc)
{
    if (!desc) {
        return 1;
    }
    INITCOMMONCONTROLSEX icc = {sizeof icc, ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);

    static Win32Wizard wiz; /* Three wizard states are too much for a small stack. */
    memset(&wiz, 0, sizeof wiz);
    InitializeSRWLock(&wiz.shown_lock);
    shimmy_wizard_init(&wiz.state, desc);

    char title[LABEL_BYTES];
    shimmy_format_clip(title, sizeof title, "%s Setup", shimmy_display_title(desc));
    ShimmyWin32WindowSpec spec = {L"ShimmyWizardWindow", wizard_wndproc, title, "wizard", WIN_W, WIN_H, &wiz};
    bool ran = shimmy_win32_open(&spec) != NULL && run_messages();
    if (ran && wiz.launch_after_close) {
        ran = launch_game(&wiz, title);
    }
    shimmy_wizard_destroy(&wiz.state);
    return ran ? 0 : 1;
}

#endif
