/* SPDX-License-Identifier: MIT */
#define _POSIX_C_SOURCE 200809L

#include "shimmy/shimmy.h"
#include "shimmy/desktop.h"
#include "shimmy/render.h"
#include "shimmy/wizard.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <unistd.h>

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>

#define PICKER_MAX_ENTRIES 512

typedef struct {
    char name[256];
    bool is_dir;
} PickerEntry;

typedef struct {
    bool open;
    bool folder_mode;
    char current_dir[SHIMMY_PATH_MAX];
    const char *filter;
    PickerEntry entries[PICKER_MAX_ENTRIES];
    int entry_count;
    int selected;
    int scroll;
} NativePicker;

typedef struct {
    ShimmyWizardState *state;
    pthread_mutex_t mu;
    int notify_fd;
    int progress_percent;
    char progress_stage[256];
    bool done;
} InstallWorker;

static int cmp_picker_entries(const void *a, const void *b)
{
    const PickerEntry *ea = (const PickerEntry *)a;
    const PickerEntry *eb = (const PickerEntry *)b;
    if (strcmp(ea->name, "..") == 0)
        return -1;
    if (strcmp(eb->name, "..") == 0)
        return 1;
    if (ea->is_dir != eb->is_dir)
        return ea->is_dir ? -1 : 1;
    return strcmp(ea->name, eb->name);
}

static void picker_load_dir(NativePicker *pk, const char *dir_path)
{
    if (!dir_path || !dir_path[0])
        dir_path = "/";
    snprintf(pk->current_dir, sizeof pk->current_dir, "%s", dir_path);
    pk->entry_count = 0;
    pk->selected = -1;
    pk->scroll = 0;

    DIR *d = opendir(pk->current_dir);
    if (!d)
        return;

    if (strcmp(pk->current_dir, "/") != 0 && pk->entry_count < PICKER_MAX_ENTRIES) {
        snprintf(pk->entries[pk->entry_count].name, sizeof pk->entries[0].name, "..");
        pk->entries[pk->entry_count].is_dir = true;
        pk->entry_count++;
    }

    struct dirent *ent;
    while ((ent = readdir(d)) != NULL && pk->entry_count < PICKER_MAX_ENTRIES) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0)
            continue;
        if (ent->d_name[0] == '.')
            continue;
        char full[SHIMMY_PATH_MAX];
        int n = snprintf(full, sizeof full, "%s/%s", pk->current_dir, ent->d_name);
        if (n <= 0 || (size_t)n >= sizeof full)
            continue;
        struct stat st;
        if (stat(full, &st) != 0)
            continue;
        bool is_dir = S_ISDIR(st.st_mode);
        if (pk->folder_mode && !is_dir)
            continue;
        if (!pk->folder_mode && !is_dir && pk->filter && pk->filter[0]) {
            if (!shimmy_match_media_filter(ent->d_name, pk->filter))
                continue;
        }
        snprintf(pk->entries[pk->entry_count].name, sizeof pk->entries[0].name, "%s", ent->d_name);
        pk->entries[pk->entry_count].is_dir = is_dir;
        pk->entry_count++;
    }
    closedir(d);

    if (pk->entry_count > 1)
        qsort(pk->entries, (size_t)pk->entry_count, sizeof(PickerEntry), cmp_picker_entries);
}

static void picker_navigate_parent(NativePicker *pk)
{
    if (strcmp(pk->current_dir, "/") == 0)
        return;
    char next[SHIMMY_PATH_MAX];
    snprintf(next, sizeof next, "%s", pk->current_dir);
    char *slash = strrchr(next, '/');
    if (!slash || slash == next)
        snprintf(next, sizeof next, "/");
    else
        *slash = '\0';
    picker_load_dir(pk, next);
}

static void picker_open(NativePicker *pk, bool folder_mode, const char *start_path, const char *filter)
{
    memset(pk, 0, sizeof *pk);
    pk->open = true;
    pk->folder_mode = folder_mode;
    pk->filter = filter;

    char dir[SHIMMY_PATH_MAX];
    dir[0] = '\0';
    if (start_path && start_path[0]) {
        struct stat st;
        if (stat(start_path, &st) == 0 && S_ISDIR(st.st_mode)) {
            snprintf(dir, sizeof dir, "%s", start_path);
        } else {
            snprintf(dir, sizeof dir, "%s", start_path);
            char *slash = strrchr(dir, '/');
            if (slash && slash != dir) {
                *slash = '\0';
                if (stat(dir, &st) != 0 || !S_ISDIR(st.st_mode))
                    dir[0] = '\0';
            } else {
                dir[0] = '\0';
            }
        }
    }
    if (!dir[0]) {
        const char *home = getenv("HOME");
        snprintf(dir, sizeof dir, "%s", (home && home[0]) ? home : "/");
    }
    picker_load_dir(pk, dir);
}

static void picker_render_overlay(ShimmyRenderContext *ctx,
                                  const NativePicker *pk,
                                  uint32_t accent,
                                  uint8_t *rgba,
                                  int w,
                                  int h,
                                  ShimmyRect *list_rect_out,
                                  ShimmyRect *btn_cancel_out,
                                  ShimmyRect *btn_select_out)
{
    ShimmyRect scrim = {0, 0, w, h};
    shimmy_draw_fill_rect(rgba, w, h, scrim, 0xA0000000u);

    int mw = w - 140;
    int mh = h - 100;
    if (mw < 420) mw = 420;
    if (mh < 320) mh = 320;
    int mx = (w - mw) / 2;
    int my = (h - mh) / 2;

    ShimmyRect modal = {mx, my, mw, mh};
    shimmy_draw_rounded_rect(rgba, w, h, modal, 10, 0xFFF8FAFCu);
    shimmy_draw_stroke_rect(rgba, w, h, modal, 0xFF94A3B8u);

    const char *title = pk->folder_mode ? "Choose Install Folder" : "Choose Game Media";
    shimmy_draw_text(ctx, rgba, w, h, mx + 20, my + 16, 18, 0x0F172Au, title, mw - 40);
    shimmy_draw_text(ctx, rgba, w, h, mx + 20, my + 44, 12, 0x475569u, pk->current_dir, mw - 40);

    ShimmyRect list_r = {mx + 20, my + 68, mw - 40, mh - 134};
    shimmy_draw_rounded_rect(rgba, w, h, list_r, 6, 0xFFFFFFFFu);
    shimmy_draw_stroke_rect(rgba, w, h, list_r, 0xFFCBD5E1u);

    int row_h = 26;
    int visible = list_r.h / row_h;
    for (int i = 0; i < visible; ++i) {
        int idx = pk->scroll + i;
        if (idx >= pk->entry_count)
            break;
        ShimmyRect row = {list_r.x + 2, list_r.y + 2 + i * row_h, list_r.w - 4, row_h};
        bool sel = (idx == pk->selected);
        if (sel)
            shimmy_draw_fill_rect(rgba, w, h, row, 0xFF000000u | accent);
        else if (i % 2 == 1)
            shimmy_draw_fill_rect(rgba, w, h, row, 0xFFF8FAFCu);

        char label[280];
        if (pk->entries[idx].is_dir)
            snprintf(label, sizeof label, "[DIR] %s", pk->entries[idx].name);
        else
            snprintf(label, sizeof label, "      %s", pk->entries[idx].name);
        shimmy_draw_text(ctx, rgba, w, h, row.x + 10, row.y + 6, 13,
                         sel ? 0xFFFFFFu : 0x0F172Au, label, row.w - 20);
    }

    ShimmyRect btn_cancel = {mx + mw - 224, my + mh - 50, 96, 34};
    ShimmyRect btn_select = {mx + mw - 116, my + mh - 50, 96, 34};
    shimmy_draw_rounded_rect(rgba, w, h, btn_cancel, 6, 0xFFFFFFFFu);
    shimmy_draw_stroke_rect(rgba, w, h, btn_cancel, 0xFFCBD5E1u);
    shimmy_draw_text(ctx, rgba, w, h, btn_cancel.x + 24, btn_cancel.y + 10, 14, 0x334155u, "Cancel", 60);

    shimmy_draw_rounded_rect(rgba, w, h, btn_select, 6, 0xFF000000u | accent);
    shimmy_draw_text(ctx, rgba, w, h, btn_select.x + 24, btn_select.y + 10, 14, 0xFFFFFFu, "Select", 60);

    *list_rect_out = list_r;
    *btn_cancel_out = btn_cancel;
    *btn_select_out = btn_select;
}

static bool point_in_rect(ShimmyRect r, int x, int y)
{
    return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

static void worker_progress_cb(int percent, const char *stage, void *userdata)
{
    InstallWorker *wk = (InstallWorker *)userdata;
    pthread_mutex_lock(&wk->mu);
    wk->progress_percent = percent;
    snprintf(wk->progress_stage, sizeof wk->progress_stage, "%s", stage ? stage : "");
    pthread_mutex_unlock(&wk->mu);
    uint8_t byte = 1;
    if (write(wk->notify_fd, &byte, 1) < 0)
        (void)errno;
}

static void *worker_thread_main(void *arg)
{
    InstallWorker *wk = (InstallWorker *)arg;
    shimmy_wizard_execute_install(wk->state, worker_progress_cb, wk);
    pthread_mutex_lock(&wk->mu);
    wk->done = true;
    pthread_mutex_unlock(&wk->mu);
    uint8_t byte = 2;
    if (write(wk->notify_fd, &byte, 1) < 0)
        (void)errno;
    return NULL;
}

static void rgba_to_x11_bgra(const uint8_t *rgba, uint8_t *xbuf, int w, int h)
{
    size_t count = (size_t)w * (size_t)h;
    for (size_t i = 0; i < count; ++i) {
        xbuf[i * 4 + 0] = rgba[i * 4 + 2]; /* B */
        xbuf[i * 4 + 1] = rgba[i * 4 + 1]; /* G */
        xbuf[i * 4 + 2] = rgba[i * 4 + 0]; /* R */
        xbuf[i * 4 + 3] = 0xFF;
    }
}

static void picker_apply_selection(NativePicker *pk, ShimmyWizardState *state)
{
    if (pk->folder_mode) {
        char chosen[SHIMMY_PATH_MAX];
        if (pk->selected >= 0 && pk->selected < pk->entry_count &&
            strcmp(pk->entries[pk->selected].name, "..") != 0) {
            int n = snprintf(chosen, sizeof chosen, "%s/%s", pk->current_dir, pk->entries[pk->selected].name);
            if (n <= 0 || (size_t)n >= sizeof chosen)
                return;
        } else {
            snprintf(chosen, sizeof chosen, "%s", pk->current_dir);
        }
        shimmy_wizard_set_destination(state, chosen);
        pk->open = false;
        return;
    }

    if (pk->selected < 0 || pk->selected >= pk->entry_count)
        return;
    PickerEntry *ent = &pk->entries[pk->selected];
    if (ent->is_dir) {
        if (strcmp(ent->name, "..") == 0) {
            picker_navigate_parent(pk);
        } else {
            char next[SHIMMY_PATH_MAX];
            int n = (strcmp(pk->current_dir, "/") == 0)
                        ? snprintf(next, sizeof next, "/%s", ent->name)
                        : snprintf(next, sizeof next, "%s/%s", pk->current_dir, ent->name);
            if (n > 0 && (size_t)n < sizeof next)
                picker_load_dir(pk, next);
        }
        return;
    }

    char chosen[SHIMMY_PATH_MAX];
    int n = (strcmp(pk->current_dir, "/") == 0)
                ? snprintf(chosen, sizeof chosen, "/%s", ent->name)
                : snprintf(chosen, sizeof chosen, "%s/%s", pk->current_dir, ent->name);
    if (n <= 0 || (size_t)n >= sizeof chosen)
        return;
    shimmy_wizard_set_media(state, chosen);
    pk->open = false;
}

int shimmy_run_gui(const ShimmyGameDescriptor *desc)
{
    if (!desc)
        return 1;

    Display *dpy = XOpenDisplay(NULL);
    if (!dpy) {
        fprintf(stderr, "shimmy: unable to open X11 display (DISPLAY not set)\n");
        return 1;
    }

    int screen = DefaultScreen(dpy);
    int width = SHIMMY_DEFAULT_WIDTH;
    int height = SHIMMY_DEFAULT_HEIGHT;
    Window win = XCreateSimpleWindow(dpy, RootWindow(dpy, screen), 80, 80,
                                     (unsigned)width, (unsigned)height, 0,
                                     BlackPixel(dpy, screen), WhitePixel(dpy, screen));

    char title_buf[256];
    snprintf(title_buf, sizeof title_buf, "%s Setup", desc->title ? desc->title : "Shimmy");
    XStoreName(dpy, win, title_buf);

    XSizeHints *hints = XAllocSizeHints();
    if (hints) {
        hints->flags = PMinSize | PMaxSize;
        hints->min_width = width;
        hints->max_width = width;
        hints->min_height = height;
        hints->max_height = height;
        XSetWMNormalHints(dpy, win, hints);
        XFree(hints);
    }

    Atom wm_delete = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
    XSetWMProtocols(dpy, win, &wm_delete, 1);

    XSelectInput(dpy, win,
                 ExposureMask | ButtonPressMask | PointerMotionMask | KeyPressMask | StructureNotifyMask);
    XMapWindow(dpy, win);

    GC gc = XCreateGC(dpy, win, 0, NULL);
    Visual *vis = DefaultVisual(dpy, screen);
    int depth = DefaultDepth(dpy, screen);

    uint8_t *rgba = (uint8_t *)calloc((size_t)width * (size_t)height * 4u, 1);
    uint8_t *xbuf = (uint8_t *)calloc((size_t)width * (size_t)height * 4u, 1);
    if (!rgba || !xbuf) {
        free(rgba);
        free(xbuf);
        XFreeGC(dpy, gc);
        XDestroyWindow(dpy, win);
        XCloseDisplay(dpy);
        return 1;
    }

    XImage *ximg = XCreateImage(dpy, vis, (unsigned)depth, ZPixmap, 0,
                                (char *)xbuf, (unsigned)width, (unsigned)height, 32, 0);

    ShimmyRenderContext *rctx = shimmy_render_create();
    ShimmyWizardState state;
    shimmy_wizard_init(&state, desc);

    ShimmyRenderOptions ropts = {SHIMMY_CTRL_NONE, SHIMMY_CTRL_NONE};
    ShimmyRenderLayout layout;
    memset(&layout, 0, sizeof layout);

    NativePicker picker;
    memset(&picker, 0, sizeof picker);
    ShimmyRect pk_list = {0, 0, 0, 0};
    ShimmyRect pk_cancel = {0, 0, 0, 0};
    ShimmyRect pk_select = {0, 0, 0, 0};

    int pipefd[2] = {-1, -1};
    if (pipe(pipefd) == 0) {
        fcntl(pipefd[0], F_SETFL, O_NONBLOCK);
        fcntl(pipefd[1], F_SETFL, O_NONBLOCK);
    }

    InstallWorker worker;
    memset(&worker, 0, sizeof worker);
    pthread_mutex_init(&worker.mu, NULL);
    pthread_t worker_thread;
    bool worker_active = false;

    bool running = true;
    bool dirty = true;
    bool launch_after_close = false;
    int xfd = ConnectionNumber(dpy);

    while (running) {
        if (dirty) {
            shimmy_render_wizard(rctx, &state, &ropts, rgba, width, height, &layout);
            if (picker.open) {
                uint32_t accent = desc->accent_rgb ? (desc->accent_rgb & 0xFFFFFFu) : 0x2563EBu;
                picker_render_overlay(rctx, &picker, accent, rgba, width, height,
                                      &pk_list, &pk_cancel, &pk_select);
            }
            rgba_to_x11_bgra(rgba, xbuf, width, height);
            XPutImage(dpy, win, gc, ximg, 0, 0, 0, 0, (unsigned)width, (unsigned)height);
            XFlush(dpy);
            dirty = false;
        }

        if (XPending(dpy) == 0) {
            fd_set rfds;
            FD_ZERO(&rfds);
            FD_SET(xfd, &rfds);
            int maxfd = xfd;
            if (pipefd[0] >= 0) {
                FD_SET(pipefd[0], &rfds);
                if (pipefd[0] > maxfd)
                    maxfd = pipefd[0];
            }
            if (select(maxfd + 1, &rfds, NULL, NULL, NULL) > 0) {
                if (pipefd[0] >= 0 && FD_ISSET(pipefd[0], &rfds)) {
                    uint8_t drain[32];
                    while (read(pipefd[0], drain, sizeof drain) > 0) {
                    }
                    bool done = false;
                    pthread_mutex_lock(&worker.mu);
                    done = worker.done;
                    pthread_mutex_unlock(&worker.mu);
                    if (done && worker_active) {
                        pthread_join(worker_thread, NULL);
                        worker_active = false;
                    }
                    dirty = true;
                }
            }
        }

        while (XPending(dpy) > 0) {
            XEvent ev;
            XNextEvent(dpy, &ev);

            if (ev.type == Expose) {
                dirty = true;
            } else if (ev.type == ClientMessage) {
                if ((Atom)ev.xclient.data.l[0] == wm_delete && !worker_active)
                    running = false;
            } else if (ev.type == MotionNotify) {
                if (!picker.open) {
                    ShimmyControlId h_id = shimmy_render_hit_test(&layout, ev.xmotion.x, ev.xmotion.y);
                    if (h_id != ropts.hovered) {
                        ropts.hovered = h_id;
                        dirty = true;
                    }
                }
            } else if (ev.type == ButtonPress) {
                int mx = ev.xbutton.x;
                int my = ev.xbutton.y;

                if (picker.open) {
                    if (ev.xbutton.button == Button4 && picker.scroll > 0) {
                        picker.scroll--;
                        dirty = true;
                    } else if (ev.xbutton.button == Button5 && picker.scroll + 1 < picker.entry_count) {
                        picker.scroll++;
                        dirty = true;
                    } else if (ev.xbutton.button == Button1) {
                        if (point_in_rect(pk_cancel, mx, my)) {
                            picker.open = false;
                            dirty = true;
                        } else if (point_in_rect(pk_select, mx, my)) {
                            picker_apply_selection(&picker, &state);
                            dirty = true;
                        } else if (point_in_rect(pk_list, mx, my)) {
                            int row = (my - pk_list.y - 2) / 26;
                            int idx = picker.scroll + row;
                            if (idx >= 0 && idx < picker.entry_count) {
                                if (picker.selected == idx) {
                                    picker_apply_selection(&picker, &state);
                                } else {
                                    picker.selected = idx;
                                }
                                dirty = true;
                            }
                        }
                    }
                    continue;
                }

                if (ev.xbutton.button != Button1)
                    continue;

                ShimmyControlId cid = shimmy_render_hit_test(&layout, mx, my);
                if (cid == SHIMMY_CTRL_MEDIA_FIELD || cid == SHIMMY_CTRL_DIR_FIELD) {
                    ropts.focused = cid;
                    dirty = true;
                } else if (cid == SHIMMY_CTRL_BROWSE_MEDIA) {
                    picker_open(&picker, false, state.media_path, desc->media_filter);
                    dirty = true;
                } else if (cid == SHIMMY_CTRL_BROWSE_DIR) {
                    picker_open(&picker, true, state.install_dir, NULL);
                    dirty = true;
                } else if (cid == SHIMMY_CTRL_TOGGLE_DESKTOP) {
                    state.create_desktop_shortcut = !state.create_desktop_shortcut;
                    dirty = true;
                } else if (cid == SHIMMY_CTRL_TOGGLE_MENU) {
                    state.create_menu_shortcut = !state.create_menu_shortcut;
                    dirty = true;
                } else if (cid == SHIMMY_CTRL_TOGGLE_LAUNCH) {
                    state.launch_on_finish = !state.launch_on_finish;
                    dirty = true;
                } else if (cid == SHIMMY_CTRL_CANCEL) {
                    if (!worker_active)
                        running = false;
                } else if (cid == SHIMMY_CTRL_BACK) {
                    if (shimmy_wizard_go_back(&state))
                        dirty = true;
                } else if (cid == SHIMMY_CTRL_NEXT) {
                    if (state.step == SHIMMY_STEP_READY && !worker_active) {
                        state.step = SHIMMY_STEP_INSTALLING;
                        worker.state = &state;
                        worker.notify_fd = pipefd[1];
                        worker.done = false;
                        if (pthread_create(&worker_thread, NULL, worker_thread_main, &worker) == 0)
                            worker_active = true;
                        else
                            shimmy_wizard_execute_install(&state, NULL, NULL);
                        dirty = true;
                    } else if (state.step == SHIMMY_STEP_FINISH) {
                        if (state.install_succeeded && state.launch_on_finish)
                            launch_after_close = true;
                        running = false;
                    } else if (shimmy_wizard_go_next(&state)) {
                        dirty = true;
                    }
                }
            } else if (ev.type == KeyPress) {
                char buf[16];
                KeySym ks = NoSymbol;
                int len = XLookupString(&ev.xkey, buf, sizeof buf - 1, &ks, NULL);
                buf[len > 0 ? len : 0] = '\0';

                if (picker.open) {
                    if (ks == XK_Escape) {
                        picker.open = false;
                        dirty = true;
                    } else if (ks == XK_Up && picker.selected > 0) {
                        picker.selected--;
                        if (picker.selected < picker.scroll)
                            picker.scroll = picker.selected;
                        dirty = true;
                    } else if (ks == XK_Down && picker.selected + 1 < picker.entry_count) {
                        picker.selected++;
                        dirty = true;
                    } else if (ks == XK_Return || ks == XK_KP_Enter) {
                        picker_apply_selection(&picker, &state);
                        dirty = true;
                    }
                    continue;
                }

                if (ks == XK_Escape && !worker_active) {
                    running = false;
                } else if (ks == XK_Return || ks == XK_KP_Enter) {
                    if (ropts.focused == SHIMMY_CTRL_MEDIA_FIELD) {
                        shimmy_wizard_set_media(&state, state.media_path);
                        dirty = true;
                    } else if (ropts.focused == SHIMMY_CTRL_DIR_FIELD) {
                        shimmy_wizard_set_destination(&state, state.install_dir);
                        dirty = true;
                    } else if (state.step == SHIMMY_STEP_READY && !worker_active) {
                        state.step = SHIMMY_STEP_INSTALLING;
                        worker.state = &state;
                        worker.notify_fd = pipefd[1];
                        worker.done = false;
                        if (pthread_create(&worker_thread, NULL, worker_thread_main, &worker) == 0)
                            worker_active = true;
                        dirty = true;
                    } else if (state.step == SHIMMY_STEP_FINISH) {
                        if (state.install_succeeded && state.launch_on_finish)
                            launch_after_close = true;
                        running = false;
                    } else if (shimmy_wizard_go_next(&state)) {
                        dirty = true;
                    }
                } else if (ks == XK_BackSpace) {
                    if (ropts.focused == SHIMMY_CTRL_MEDIA_FIELD && state.media_path[0]) {
                        state.media_path[strlen(state.media_path) - 1] = '\0';
                        dirty = true;
                    } else if (ropts.focused == SHIMMY_CTRL_DIR_FIELD && state.install_dir[0]) {
                        state.install_dir[strlen(state.install_dir) - 1] = '\0';
                        shimmy_wizard_refresh_version(&state);
                        dirty = true;
                    }
                } else if (len == 1 && (unsigned char)buf[0] >= 32 && (unsigned char)buf[0] < 127) {
                    if (ropts.focused == SHIMMY_CTRL_MEDIA_FIELD) {
                        size_t cur = strlen(state.media_path);
                        if (cur + 1 < sizeof state.media_path) {
                            state.media_path[cur] = buf[0];
                            state.media_path[cur + 1] = '\0';
                            dirty = true;
                        }
                    } else if (ropts.focused == SHIMMY_CTRL_DIR_FIELD) {
                        size_t cur = strlen(state.install_dir);
                        if (cur + 1 < sizeof state.install_dir) {
                            state.install_dir[cur] = buf[0];
                            state.install_dir[cur + 1] = '\0';
                            shimmy_wizard_refresh_version(&state);
                            dirty = true;
                        }
                    }
                }
            }
        }
    }

    if (worker_active)
        pthread_join(worker_thread, NULL);
    pthread_mutex_destroy(&worker.mu);
    if (pipefd[0] >= 0) close(pipefd[0]);
    if (pipefd[1] >= 0) close(pipefd[1]);

    if (launch_after_close)
        shimmy_wizard_launch_installed_game(&state);

    shimmy_wizard_destroy(&state);
    shimmy_render_destroy(rctx);

    ximg->data = NULL;
    XDestroyImage(ximg);
    free(xbuf);
    free(rgba);
    XFreeGC(dpy, gc);
    XDestroyWindow(dpy, win);
    XCloseDisplay(dpy);
    return 0;
}
