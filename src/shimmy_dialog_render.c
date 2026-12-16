/* SPDX-License-Identifier: MIT */
/* RGBA renderer for the shared crash report and uninstall dialog. It reuses the wizard's drawing
 * primitives and colors so every Shimmy window shares one look. */

#include "shimmy/dialog.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#define FOOTER_H 68
#define BUTTON_H 34
#define BUTTON_GAP 12
#define CHOICE_H 30

bool shimmy_dialog_copy_text(ShimmyDialogHost *host, const char *text)
{
    return host && host->copy_text && host->copy_text(host, text);
}

bool shimmy_dialog_open_folder(ShimmyDialogHost *host, const char *path)
{
    return host && host->open_folder && host->open_folder(host, path);
}

bool shimmy_dialog_open_url(ShimmyDialogHost *host, const char *url)
{
    return host && host->open_url && host->open_url(host, url);
}

bool shimmy_dialog_open_link(ShimmyDialogModel *m, ShimmyDialogHost *host)
{
    if (!m || !m->link_url || !m->link_url[0])
        return false;
    if (shimmy_dialog_open_url(host, m->link_url))
        return true;
    snprintf(m->status, sizeof m->status, "No browser opened. Visit %.200s", m->link_url);
    m->status_is_error = true;
    return false;
}

int shimmy_dialog_sidebar_width(const ShimmyDialogModel *m, int width)
{
    if (!m || m->plain)
        return 0;
    int w = width / 3;
    return w > 260 ? 260 : (w < 210 ? 210 : w);
}

static uint32_t accent_of(const ShimmyDialogModel *m)
{
    return (m->desc && m->desc->accent_rgb) ? (m->desc->accent_rgb & 0xFFFFFFu) : 0x2563EBu;
}

static uint32_t darken(uint32_t rgb, int d)
{
    int r = (int)((rgb >> 16) & 0xFFu) - d;
    int g = (int)((rgb >> 8) & 0xFFu) - d;
    int b = (int)(rgb & 0xFFu) - d;
    r = r < 0 ? 0 : r;
    g = g < 0 ? 0 : g;
    b = b < 0 ? 0 : b;
    return ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

static uint32_t contrast(uint32_t rgb)
{
    int r = (int)((rgb >> 16) & 0xFFu);
    int g = (int)((rgb >> 8) & 0xFFu);
    int b = (int)(rgb & 0xFFu);
    return (r * 299 + g * 587 + b * 114) / 1000 > 160 ? 0x111827u : 0xFFFFFFu;
}

int shimmy_dialog_count_lines(const char *text)
{
    if (!text || !text[0])
        return 0;
    int lines = 1;
    for (const char *p = text; *p; ++p)
        if (*p == '\n' && p[1])
            ++lines;
    return lines;
}

static void add_hit(ShimmyDialogLayout *l, int kind, int index, ShimmyRect r, bool enabled)
{
    if (!l || l->hit_count >= sizeof l->hits / sizeof l->hits[0])
        return;
    ShimmyDialogHit *h = &l->hits[l->hit_count++];
    h->kind = kind;
    h->index = index;
    h->rect = r;
    h->enabled = enabled;
}

static bool is_hovered(const ShimmyDialogHit *hv, int kind, int index)
{
    return hv && hv->kind == kind && hv->index == index;
}

static int button_width(const char *label)
{
    int w = (int)strlen(label ? label : "") * 8 + 36;
    return w < 96 ? 96 : w;
}

/* Draws text lines split on '\n' and answers the number drawn. */
static int draw_lines(ShimmyRenderContext *ctx,
                      uint8_t *rgba,
                      int w,
                      int h,
                      int x,
                      int y,
                      int px,
                      int line_h,
                      uint32_t rgb,
                      const char *text,
                      int max_w,
                      int first_line,
                      int max_lines)
{
    if (!text)
        return 0;
    int index = 0;
    int drawn = 0;
    const char *p = text;
    char line[512];
    while (*p && drawn < max_lines) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        if (index >= first_line) {
            size_t n = len < sizeof line - 1 ? len : sizeof line - 1;
            size_t o = 0;
            for (size_t i = 0; i < n; ++i)
                line[o++] = p[i] == '\t' ? ' ' : p[i];
            line[o] = '\0';
            if (o)
                shimmy_draw_text(ctx, rgba, w, h, x, y + drawn * line_h, px, rgb, line, max_w);
            ++drawn;
        }
        ++index;
        if (!nl)
            break;
        p = nl + 1;
    }
    return drawn;
}

bool shimmy_render_dialog(ShimmyRenderContext *ctx,
                          const ShimmyDialogModel *m,
                          const ShimmyDialogHit *hovered,
                          int body_scroll,
                          uint8_t *rgba,
                          int width,
                          int height,
                          ShimmyDialogLayout *layout)
{
    if (!m || !rgba || width < 480 || height < 360)
        return false;
    if (layout)
        memset(layout, 0, sizeof *layout);
    uint32_t accent = accent_of(m);

    int sidebar_w = shimmy_dialog_sidebar_width(m, width);
    ShimmyRect content = {sidebar_w, 0, width - sidebar_w, height};
    shimmy_draw_fill_rect(rgba, width, height, content, 0xFFF8FAFCu);

    if (sidebar_w > 0) {
        ShimmyRect sidebar = {0, 0, sidebar_w, height};
        ShimmyRect stripe = {0, 0, sidebar_w, 6};
        shimmy_draw_fill_rect(rgba, width, height, sidebar, 0xFF141821u);
        shimmy_draw_fill_rect(rgba, width, height, stripe, 0xFF000000u | accent);
        ShimmyRect divider = {sidebar_w, 0, 1, height};
        shimmy_draw_fill_rect(rgba, width, height, divider, 0xFFE2E8F0u);

        /* Sidebar brand: the game icon, title, version and caption. */
        ShimmyRect icon_box = {24, 28, 48, 48};
        shimmy_draw_brand_icon(ctx, rgba, width, height, icon_box, m->desc, true);
        shimmy_draw_text(ctx, rgba, width, height, 24, 92, 20, 0xF8FAFCu, shimmy_display_title(m->desc),
                         sidebar_w - 40);
        char ver[64];
        snprintf(ver, sizeof ver, "v%s", (m->desc && m->desc->version) ? m->desc->version : "0.0.0");
        ShimmyRect pill = {24, 122, sidebar_w - 48, 26};
        shimmy_draw_rounded_rect(rgba, width, height, pill, 13, 0xFF1E2432u);
        shimmy_draw_text(ctx, rgba, width, height, pill.x + 12, pill.y + 6, 13, 0xCBD5E1u, ver, pill.w - 24);
        if (m->caption[0]) {
            ShimmyRect cap = {14, 170, sidebar_w - 28, 36};
            shimmy_draw_rounded_rect(rgba, width, height, cap, 8, 0xFF1F2636u);
            ShimmyRect dot = {26, 182, 12, 12};
            shimmy_draw_rounded_rect(rgba, width, height, dot, 6, 0xFF000000u | accent);
            shimmy_draw_text(ctx, rgba, width, height, 48, 180, 14, 0xFFFFFFu, m->caption, sidebar_w - 72);
        }
    }

    /* Header. */
    int cx = sidebar_w + 32;
    int cw = width - sidebar_w - 64;
    shimmy_draw_text(ctx, rgba, width, height, cx, 32, 22, 0x0F172Au, m->heading, cw);
    int summary_lines = draw_lines(ctx, rgba, width, height, cx, 64, 13, 18, 0x475569u, m->summary, cw, 0, 3);
    int y = 64 + (summary_lines > 0 ? summary_lines : 1) * 18 + 12;
    ShimmyRect hdr_div = {cx, y, cw, 1};
    shimmy_draw_fill_rect(rgba, width, height, hdr_div, 0xFFE2E8F0u);
    y += 16;

    /* Choices. */
    for (size_t i = 0; i < m->choice_count && i < SHIMMY_DIALOG_MAX_CHOICES; ++i) {
        ShimmyRect row = {cx, y, cw, CHOICE_H};
        bool on = (int)i == m->choice;
        bool hv = is_hovered(hovered, SHIMMY_DIALOG_HIT_CHOICE, (int)i) && !m->busy;
        if (hv)
            shimmy_draw_rounded_rect(rgba, width, height, row, 6, 0xFFEEF2F6u);
        ShimmyRect ring = {cx + 6, y + 6, 18, 18};
        shimmy_draw_rounded_rect(rgba, width, height, ring, 9, 0xFF000000u | (on ? accent : 0x94A3B8u));
        ShimmyRect hole = {cx + 8, y + 8, 14, 14};
        shimmy_draw_rounded_rect(rgba, width, height, hole, 7, 0xFFFFFFFFu);
        if (on) {
            ShimmyRect dot = {cx + 11, y + 11, 8, 8};
            shimmy_draw_rounded_rect(rgba, width, height, dot, 4, 0xFF000000u | accent);
        }
        shimmy_draw_text(ctx, rgba, width, height, cx + 34, y + 8, 14, m->busy ? 0x94A3B8u : 0x1E293Bu,
                         m->choices[i], cw - 40);
        add_hit(layout, SHIMMY_DIALOG_HIT_CHOICE, (int)i, row, !m->busy);
        y += CHOICE_H + 4;
    }
    if (m->choice_count)
        y += 8;

    /* Body. */
    int status_y = height - FOOTER_H - 26;
    if (m->body) {
        ShimmyRect box = {cx, y, cw, status_y - 8 - y};
        if (box.h > 40) {
            shimmy_draw_rounded_rect(rgba, width, height, box, 6, 0xFFFFFFFFu);
            shimmy_draw_stroke_rect(rgba, width, height, box, 0xFFCBD5E1u);
            int visible = (box.h - 16) / SHIMMY_DIALOG_BODY_LINE_H;
            int total = shimmy_dialog_count_lines(m->body);
            draw_lines(ctx, rgba, width, height, box.x + 12, box.y + 8, 12, SHIMMY_DIALOG_BODY_LINE_H, 0x1E293Bu,
                       m->body, box.w - 24, body_scroll, visible);
            if (total > visible && visible > 0) {
                int track_h = box.h - 8;
                int thumb_h = track_h * visible / total;
                thumb_h = thumb_h < 20 ? 20 : thumb_h;
                int max_scroll = total - visible;
                int thumb_y = box.y + 4 + (track_h - thumb_h) * (body_scroll > max_scroll ? max_scroll : body_scroll) /
                                              (max_scroll ? max_scroll : 1);
                ShimmyRect thumb = {box.x + box.w - 8, thumb_y, 4, thumb_h};
                shimmy_draw_rounded_rect(rgba, width, height, thumb, 2, 0xFF94A3B8u);
            }
            if (layout) {
                layout->body_rect = box;
                layout->body_visible_lines = visible;
                layout->body_total_lines = total;
            }
            add_hit(layout, SHIMMY_DIALOG_HIT_BODY, 0, box, true);
        }
    }

    /* Status. */
    if (m->status[0])
        shimmy_draw_text(ctx, rgba, width, height, cx, status_y, 13, m->status_is_error ? 0xB91C1Cu : 0x15803Du,
                         m->status, cw);

    /* Footer buttons, right aligned in model order. */
    ShimmyRect fdiv = {sidebar_w, height - FOOTER_H, width - sidebar_w, 1};
    shimmy_draw_fill_rect(rgba, width, height, fdiv, 0xFFE2E8F0u);
    int total_w = 0;
    for (size_t i = 0; i < m->button_count && i < SHIMMY_DIALOG_MAX_BUTTONS; ++i)
        total_w += button_width(m->buttons[i].label) + (i ? BUTTON_GAP : 0);
    int bx = width - 32 - total_w;
    if (bx < cx)
        bx = cx;

    /* Footer link, left of the buttons. */
    if (m->link_url && m->link_url[0]) {
        int ly = height - 52 + (BUTTON_H - 14) / 2 - 1;
        int lx = cx;
        int room = bx - 16 - lx;
        if (m->link_caption && m->link_caption[0] && room > 0) {
            char cap[96];
            snprintf(cap, sizeof cap, "%s:", m->link_caption);
            lx += shimmy_draw_text(ctx, rgba, width, height, lx, ly + 1, 13, 0x475569u, cap, room) + 8;
            room = bx - 16 - lx;
        }
        if (room > 0) {
            bool hv = is_hovered(hovered, SHIMMY_DIALOG_HIT_LINK, 0);
            ShimmyRect r = shimmy_draw_link(ctx, rgba, width, height, lx, ly, 14, m->link_url, room, hv);
            add_hit(layout, SHIMMY_DIALOG_HIT_LINK, 0, r, true);
        }
    }

    for (size_t i = 0; i < m->button_count && i < SHIMMY_DIALOG_MAX_BUTTONS; ++i) {
        const ShimmyDialogButton *b = &m->buttons[i];
        int bw = button_width(b->label);
        ShimmyRect r = {bx, height - 52, bw, BUTTON_H};
        bool enabled = b->enabled && !m->busy;
        bool hv = enabled && is_hovered(hovered, SHIMMY_DIALOG_HIT_BUTTON, (int)i);
        uint32_t bg = b->primary ? accent : 0xFFFFFFu;
        uint32_t fg = b->primary ? contrast(accent) : 0x334155u;
        if (!enabled) {
            bg = 0xCBD5E1u;
            fg = 0x64748Bu;
        } else if (hv) {
            bg = darken(bg, 18);
        }
        shimmy_draw_rounded_rect(rgba, width, height, r, 6, 0xFF000000u | bg);
        if (!b->primary)
            shimmy_draw_stroke_rect(rgba, width, height, r, 0xFFCBD5E1u);
        int tx = r.x + (r.w - (int)strlen(b->label ? b->label : "") * 7) / 2;
        if (tx < r.x + 8)
            tx = r.x + 8;
        shimmy_draw_text(ctx, rgba, width, height, tx, r.y + (r.h - 14) / 2, 14, fg, b->label ? b->label : "", r.w - 16);
        add_hit(layout, SHIMMY_DIALOG_HIT_BUTTON, (int)i, r, enabled);
        bx += bw + BUTTON_GAP;
    }
    return true;
}

ShimmyDialogHit shimmy_dialog_hit_test(const ShimmyDialogLayout *layout, int x, int y)
{
    ShimmyDialogHit none;
    memset(&none, 0, sizeof none);
    if (!layout)
        return none;
    for (size_t i = 0; i < layout->hit_count; ++i) {
        const ShimmyDialogHit *h = &layout->hits[i];
        if (x >= h->rect.x && x < h->rect.x + h->rect.w && y >= h->rect.y && y < h->rect.y + h->rect.h)
            return *h;
    }
    return none;
}
