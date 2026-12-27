/* SPDX-License-Identifier: MIT */
/* Linux RGBA renderer for the shared crash report and uninstall dialog. It reuses the wizard's
 * drawing primitives and colors so every Linux Shimmy window shares one look. */

#include "shimmy/dialog.h"
#include "shimmy_render_internal.h"
#include "shimmy_format.h"

#include <stdio.h>
#include <string.h>

/** The smallest frame, the sidebar with its brand and caption, and the header. */
enum {
    MIN_WIDTH = 480,
    MIN_HEIGHT = 360,
    SIDEBAR_SHARE = 3,
    SIDEBAR_MIN = 210,
    SIDEBAR_MAX = 260,
    STRIPE_H = 6,
    SIDEBAR_PAD = 24,
    ICON_Y = 28,
    ICON_SIZE = 48,
    TITLE_Y = 92,
    TITLE_PX = 20,
    TITLE_INSET = 40,
    PILL_Y = 122,
    PILL_H = 26,
    PILL_RADIUS = 13,
    PILL_PAD = 12,
    PILL_TEXT_Y = 6,
    CAPTION_X = 14,
    CAPTION_Y = 170,
    CAPTION_INSET = 28,
    CAPTION_H = 36,
    CAPTION_RADIUS = 8,
    CAPTION_DOT_X = 26,
    CAPTION_DOT_Y = 182,
    CAPTION_DOT = 12,
    CAPTION_DOT_RADIUS = 6,
    CAPTION_TEXT_X = 48,
    CAPTION_TEXT_Y = 180,
    CAPTION_TEXT_INSET = 72,
    MARGIN = 32,
    HEADING_Y = 32,
    HEADING_PX = 22,
    SUMMARY_Y = 64,
    SUMMARY_LINE_H = 18,
    SUMMARY_LINES = 3,
    SUMMARY_GAP = 12,
    HEADER_GAP = 16,
    SMALL_PX = 13,
    TEXT_PX = 14,
    BODY_PX = 12,
    LINE_BYTES = 512,
    VERSION_BYTES = 64
};

/** The choices, the scrolling body and the footer. */
enum {
    CHOICE_H = 30,
    CHOICE_STEP_GAP = 4,
    CHOICES_GAP = 8,
    CHOICE_RADIUS = 6,
    RING_INSET = 6,
    RING = 18,
    RING_RADIUS = 9,
    HOLE_INSET = 8,
    HOLE = 14,
    HOLE_RADIUS = 7,
    MARK_INSET = 11,
    MARK = 8,
    MARK_RADIUS = 4,
    CHOICE_TEXT_X = 34,
    CHOICE_TEXT_Y = 8,
    CHOICE_TEXT_INSET = 40,
    FOOTER_H = 68,
    STATUS_RISE = 26,
    BODY_GAP = 8,
    BODY_MIN_H = 40,
    BODY_RADIUS = 6,
    BODY_PAD_Y = 8,
    BODY_PAD_X = 12,
    BODY_WIDTH_INSET = 24,
    BODY_HEIGHT_INSET = 16,
    TRACK_INSET = 8,
    THUMB_MIN = 20,
    THUMB_TOP = 4,
    THUMB_FROM_RIGHT = 8,
    THUMB_W = 4,
    THUMB_RADIUS = 2,
    BUTTON_H = 34,
    BUTTON_GAP = 12,
    BUTTON_FROM_BOTTOM = 52,
    BUTTON_LABEL_CHAR_W = 8,
    BUTTON_LABEL_PAD = 36,
    BUTTON_MIN_W = 96,
    BUTTON_RADIUS = 6,
    BUTTON_TEXT_CHAR_W = 7,
    BUTTON_MIN_INSET = 8,
    BUTTON_TEXT_INSET = 16,
    BUTTON_HOVER_DARKEN = 18,
    BADGE_GAP = 16
};

static const uint32_t OPAQUE = 0xFF000000u;
static const uint32_t RGB_MASK = 0xFFFFFFu;

/* The colors of the dialog, as 0xRRGGBB. */
static const uint32_t DEFAULT_ACCENT = 0x2563EBu;
static const uint32_t WHITE = 0xFFFFFFu;
static const uint32_t SIDEBAR_BG = 0x141821u;
static const uint32_t CONTENT_BG = 0xF8FAFCu;
static const uint32_t LINE = 0xE2E8F0u;
static const uint32_t BORDER = 0xCBD5E1u;
static const uint32_t MUTED = 0x64748Bu;
static const uint32_t SOFT = 0x94A3B8u;
static const uint32_t INK = 0x0F172Au;
static const uint32_t BODY_INK = 0x1E293Bu;
static const uint32_t SLATE = 0x334155u;
static const uint32_t SUMMARY_INK = 0x475569u;
static const uint32_t PILL_BG = 0x1E2432u;
static const uint32_t CAPTION_BG = 0x1F2636u;
static const uint32_t HOVER_BG = 0xEEF2F6u;
static const uint32_t ERROR_INK = 0xB91C1Cu;
static const uint32_t GOOD_INK = 0x15803Du;

/** Everything the parts of one dialog frame share. */
typedef struct {
    ShimmyRenderContext *ctx;
    const ShimmyDialogModel *m;
    const ShimmyDialogHit *hovered;
    ShimmyDialogLayout *layout;
    uint8_t *rgba;
    int width;
    int height;
    uint32_t accent;
    int sidebar_w;
    int cx; /* Left edge of the content. */
    int cw; /* Width of the content. */
} Frame;

/** Where a line of text goes and how it looks. */
typedef struct {
    int x;
    int y;
    int px;
    uint32_t rgb;
    int max_width;
} Line;

/** A block of lines and which part of the text it shows. */
typedef struct {
    Line at; /* The first line. */
    int line_h;
    int first_line;
    int max_lines;
} Block;

int shimmy_dialog_sidebar_width(const ShimmyDialogModel *m, int width)
{
    if (!m || m->plain) {
        return 0;
    }
    int w = width / SIDEBAR_SHARE;
    if (w > SIDEBAR_MAX) {
        return SIDEBAR_MAX;
    }
    return w < SIDEBAR_MIN ? SIDEBAR_MIN : w;
}

/** Returns the accent color of the game behind a dialog, or the default one. */
static uint32_t accent_of(const ShimmyDialogModel *m)
{
    if (m->desc && m->desc->accent_rgb) {
        return m->desc->accent_rgb & RGB_MASK;
    }
    return DEFAULT_ACCENT;
}

int shimmy_dialog_count_lines(const char *text)
{
    if (!text || !text[0]) {
        return 0;
    }
    int lines = 1;
    for (const char *p = text; *p; ++p) {
        if (*p == '\n' && p[1]) {
            ++lines;
        }
    }
    return lines;
}

/** Records a clickable region while the layout has room. */
static void add_hit(ShimmyDialogLayout *l, int kind, int index, ShimmyRect r, bool enabled)
{
    if (!l || l->hit_count >= sizeof l->hits / sizeof l->hits[0]) {
        return;
    }
    ShimmyDialogHit *h = &l->hits[l->hit_count++];
    h->kind = kind;
    h->index = index;
    h->rect = r;
    h->enabled = enabled;
}

/** Tells whether the pointer is over one control. */
static bool is_hovered(const ShimmyDialogHit *hv, int kind, int index)
{
    return hv && hv->kind == kind && hv->index == index;
}

/** Returns the width of a button from an estimate of its label. */
static int button_width(const char *label)
{
    int w = (int)strlen(label ? label : "") * BUTTON_LABEL_CHAR_W + BUTTON_LABEL_PAD;
    return w < BUTTON_MIN_W ? BUTTON_MIN_W : w;
}

/** Draws one line of text in the frame. */
static void put_text(const Frame *f, Line line, const char *text)
{
    shimmy_draw_text(f->ctx, f->rgba, f->width, f->height, line.x, line.y, line.px, line.rgb, text, line.max_width);
}

/** Fills a rectangle of the frame with an opaque color. */
static void fill(const Frame *f, ShimmyRect r, uint32_t rgb)
{
    shimmy_draw_fill_rect(f->rgba, f->width, f->height, r, OPAQUE | rgb);
}

/** Fills a rounded rectangle of the frame with an opaque color. */
static void rounded(const Frame *f, ShimmyRect r, int radius, uint32_t rgb)
{
    shimmy_draw_rounded_rect(f->rgba, f->width, f->height, r, radius, OPAQUE | rgb);
}

/** Outlines a rectangle of the frame with an opaque color. */
static void stroke(const Frame *f, ShimmyRect r, uint32_t rgb)
{
    shimmy_draw_stroke_rect(f->rgba, f->width, f->height, r, OPAQUE | rgb);
}

/** Copies one line of at most len bytes, with every tab as a space. */
static void copy_line(char *line, size_t cap, const char *from, size_t len)
{
    size_t n = len < cap - 1 ? len : cap - 1;
    for (size_t i = 0; i < n; ++i) {
        line[i] = from[i] == '\t' ? ' ' : from[i];
    }
    line[n] = '\0';
}

/** Draws text lines split on '\n' and answers the number drawn. */
static int draw_lines(const Frame *f, const Block *block, const char *text)
{
    if (!text) {
        return 0;
    }
    int index = 0;
    int drawn = 0;
    const char *p = text;
    char line[LINE_BYTES];
    while (*p && drawn < block->max_lines) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        if (index >= block->first_line) {
            copy_line(line, sizeof line, p, len);
            if (line[0]) {
                Line at = block->at;
                at.y += drawn * block->line_h;
                put_text(f, at, line);
            }
            ++drawn;
        }
        ++index;
        if (!nl) {
            break;
        }
        p = nl + 1;
    }
    return drawn;
}

/** Draws the caption row of the sidebar. */
static void draw_caption(const Frame *f)
{
    ShimmyRect cap = {CAPTION_X, CAPTION_Y, f->sidebar_w - CAPTION_INSET, CAPTION_H};
    rounded(f, cap, CAPTION_RADIUS, CAPTION_BG);
    ShimmyRect dot = {CAPTION_DOT_X, CAPTION_DOT_Y, CAPTION_DOT, CAPTION_DOT};
    rounded(f, dot, CAPTION_DOT_RADIUS, f->accent);
    put_text(f, (Line){CAPTION_TEXT_X, CAPTION_TEXT_Y, TEXT_PX, WHITE, f->sidebar_w - CAPTION_TEXT_INSET},
             f->m->caption);
}

/** Draws the sidebar brand: the game icon, title, version and caption. */
static void draw_sidebar(const Frame *f)
{
    ShimmyRect sidebar = {0, 0, f->sidebar_w, f->height};
    ShimmyRect stripe = {0, 0, f->sidebar_w, STRIPE_H};
    fill(f, sidebar, SIDEBAR_BG);
    fill(f, stripe, f->accent);
    ShimmyRect divider = {f->sidebar_w, 0, 1, f->height};
    fill(f, divider, LINE);

    const ShimmyGameDescriptor *desc = f->m->desc;
    ShimmyRect icon_box = {SIDEBAR_PAD, ICON_Y, ICON_SIZE, ICON_SIZE};
    shimmy_draw_brand_icon(f->ctx, f->rgba, f->width, f->height, icon_box, desc, true);
    put_text(f, (Line){SIDEBAR_PAD, TITLE_Y, TITLE_PX, CONTENT_BG, f->sidebar_w - TITLE_INSET},
             shimmy_display_title(desc));
    char ver[VERSION_BYTES];
    shimmy_format_clip(ver, sizeof ver, "v%s", (desc && desc->version) ? desc->version : "0.0.0");
    ShimmyRect pill = {SIDEBAR_PAD, PILL_Y, f->sidebar_w - 2 * SIDEBAR_PAD, PILL_H};
    rounded(f, pill, PILL_RADIUS, PILL_BG);
    put_text(f, (Line){pill.x + PILL_PAD, pill.y + PILL_TEXT_Y, SMALL_PX, BORDER, pill.w - 2 * PILL_PAD}, ver);
    if (f->m->caption[0]) {
        draw_caption(f);
    }
}

/** Draws the heading, the summary and the divider, and returns where the content starts. */
static int draw_header(const Frame *f)
{
    put_text(f, (Line){f->cx, HEADING_Y, HEADING_PX, INK, f->cw}, f->m->heading);
    Block summary = {{f->cx, SUMMARY_Y, SMALL_PX, SUMMARY_INK, f->cw}, SUMMARY_LINE_H, 0, SUMMARY_LINES};
    int summary_lines = draw_lines(f, &summary, f->m->summary);
    int y = SUMMARY_Y + (summary_lines > 0 ? summary_lines : 1) * SUMMARY_LINE_H + SUMMARY_GAP;
    ShimmyRect hdr_div = {f->cx, y, f->cw, 1};
    fill(f, hdr_div, LINE);
    return y + HEADER_GAP;
}

/** Draws one radio choice at y. */
static void draw_choice(const Frame *f, size_t i, int y)
{
    const ShimmyDialogModel *m = f->m;
    ShimmyRect row = {f->cx, y, f->cw, CHOICE_H};
    bool on = (int)i == m->choice;
    if (is_hovered(f->hovered, SHIMMY_DIALOG_HIT_CHOICE, (int)i) && !m->busy) {
        rounded(f, row, CHOICE_RADIUS, HOVER_BG);
    }
    ShimmyRect ring = {f->cx + RING_INSET, y + RING_INSET, RING, RING};
    rounded(f, ring, RING_RADIUS, on ? f->accent : SOFT);
    ShimmyRect hole = {f->cx + HOLE_INSET, y + HOLE_INSET, HOLE, HOLE};
    rounded(f, hole, HOLE_RADIUS, WHITE);
    if (on) {
        ShimmyRect dot = {f->cx + MARK_INSET, y + MARK_INSET, MARK, MARK};
        rounded(f, dot, MARK_RADIUS, f->accent);
    }
    Line label = {f->cx + CHOICE_TEXT_X, y + CHOICE_TEXT_Y, TEXT_PX, m->busy ? SOFT : BODY_INK,
                  f->cw - CHOICE_TEXT_INSET};
    put_text(f, label, m->choices[i]);
    add_hit(f->layout, SHIMMY_DIALOG_HIT_CHOICE, (int)i, row, !m->busy);
}

/** Draws every choice and returns where the body starts. */
static int draw_choices(const Frame *f, int y)
{
    for (size_t i = 0; i < f->m->choice_count && i < SHIMMY_DIALOG_MAX_CHOICES; ++i) {
        draw_choice(f, i, y);
        y += CHOICE_H + CHOICE_STEP_GAP;
    }
    if (f->m->choice_count) {
        y += CHOICES_GAP;
    }
    return y;
}

/** Draws the scroll thumb of a body that holds more lines than it shows. */
static void draw_thumb(const Frame *f, ShimmyRect box, int scroll, int visible, int total)
{
    int track_h = box.h - TRACK_INSET;
    int thumb_h = track_h * visible / total;
    thumb_h = thumb_h < THUMB_MIN ? THUMB_MIN : thumb_h;
    int max_scroll = total - visible;
    int shown = scroll > max_scroll ? max_scroll : scroll;
    int span = max_scroll ? max_scroll : 1;
    int thumb_y = box.y + THUMB_TOP + (track_h - thumb_h) * shown / span;
    ShimmyRect thumb = {box.x + box.w - THUMB_FROM_RIGHT, thumb_y, THUMB_W, thumb_h};
    rounded(f, thumb, THUMB_RADIUS, SOFT);
}

/** Draws the scrolling text body between y and the status line, when there is room. */
static void draw_body(const Frame *f, int y, int status_y, int scroll)
{
    ShimmyRect box = {f->cx, y, f->cw, status_y - BODY_GAP - y};
    if (box.h <= BODY_MIN_H) {
        return;
    }
    rounded(f, box, BODY_RADIUS, WHITE);
    stroke(f, box, BORDER);
    /* box.h is over the minimum, so the difference is positive. */
    int visible = (int)((unsigned)(box.h - BODY_HEIGHT_INSET) / (unsigned)SHIMMY_DIALOG_BODY_LINE_H);
    int total = shimmy_dialog_count_lines(f->m->body);
    Block body = {{box.x + BODY_PAD_X, box.y + BODY_PAD_Y, BODY_PX, BODY_INK, box.w - BODY_WIDTH_INSET},
                  SHIMMY_DIALOG_BODY_LINE_H,
                  scroll,
                  visible};
    draw_lines(f, &body, f->m->body);
    if (total > visible && visible > 0) {
        draw_thumb(f, box, scroll, visible, total);
    }
    if (f->layout) {
        f->layout->body_rect = box;
        f->layout->body_visible_lines = visible;
        f->layout->body_total_lines = total;
    }
    add_hit(f->layout, SHIMMY_DIALOG_HIT_BODY, 0, box, true);
}

/** Draws the support badge at the footer left when it fits before the buttons. */
static void draw_badge(const Frame *f, int buttons_x)
{
    const ShimmyDialogModel *m = f->m;
    if (!(m->link_url && m->link_url[0] && buttons_x - BADGE_GAP - f->cx >= SHIMMY_SUPPORT_BADGE_W)) {
        return;
    }
    ShimmyRect r = {f->cx, f->height - BUTTON_FROM_BOTTOM + (BUTTON_H - SHIMMY_SUPPORT_BADGE_H) / 2,
                    SHIMMY_SUPPORT_BADGE_W, SHIMMY_SUPPORT_BADGE_H};
    bool hv = is_hovered(f->hovered, SHIMMY_DIALOG_HIT_LINK, 0);
    if (shimmy_draw_support_badge(f->rgba, f->width, f->height, r.x, r.y, hv)) {
        add_hit(f->layout, SHIMMY_DIALOG_HIT_LINK, 0, r, true);
    }
}

/** Draws one footer button with its left edge at x. */
static void draw_button(const Frame *f, size_t i, int x)
{
    const ShimmyDialogButton *b = &f->m->buttons[i];
    ShimmyRect r = {x, f->height - BUTTON_FROM_BOTTOM, button_width(b->label), BUTTON_H};
    bool enabled = b->enabled && !f->m->busy;
    bool hv = enabled && is_hovered(f->hovered, SHIMMY_DIALOG_HIT_BUTTON, (int)i);
    uint32_t bg = b->primary ? f->accent : WHITE;
    uint32_t fg = b->primary ? shimmy_contrast_rgb(f->accent) : SLATE;
    if (!enabled) {
        bg = BORDER;
        fg = MUTED;
    } else if (hv) {
        bg = shimmy_darken_rgb(bg, BUTTON_HOVER_DARKEN);
    }
    rounded(f, r, BUTTON_RADIUS, bg);
    if (!b->primary) {
        stroke(f, r, BORDER);
    }
    const char *text = b->label ? b->label : "";
    int inset = (r.w - (int)strlen(text) * BUTTON_TEXT_CHAR_W) / 2;
    int tx = r.x + (inset < BUTTON_MIN_INSET ? BUTTON_MIN_INSET : inset);
    put_text(f, (Line){tx, r.y + (r.h - TEXT_PX) / 2, TEXT_PX, fg, r.w - BUTTON_TEXT_INSET}, text);
    add_hit(f->layout, SHIMMY_DIALOG_HIT_BUTTON, (int)i, r, enabled);
}

/** Returns where the first button starts, so the row ends at the right margin. */
static int buttons_left(const Frame *f)
{
    int total_w = 0;
    for (size_t i = 0; i < f->m->button_count && i < SHIMMY_DIALOG_MAX_BUTTONS; ++i) {
        total_w += button_width(f->m->buttons[i].label) + (i ? BUTTON_GAP : 0);
    }
    int bx = f->width - MARGIN - total_w;
    return bx < f->cx ? f->cx : bx;
}

/** Draws the footer divider, the support badge and the buttons, right aligned in model order. */
static void draw_footer(const Frame *f)
{
    ShimmyRect fdiv = {f->sidebar_w, f->height - FOOTER_H, f->width - f->sidebar_w, 1};
    fill(f, fdiv, LINE);
    int bx = buttons_left(f);

    /* Support badge at the footer left, centered on the button row. */
    draw_badge(f, bx);

    for (size_t i = 0; i < f->m->button_count && i < SHIMMY_DIALOG_MAX_BUTTONS; ++i) {
        draw_button(f, i, bx);
        bx += button_width(f->m->buttons[i].label) + BUTTON_GAP;
    }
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
    bool missing = !m || !rgba;
    bool too_small = width < MIN_WIDTH || height < MIN_HEIGHT;
    if (missing || too_small) {
        return false;
    }
    if (layout) {
        memset(layout, 0, sizeof *layout);
    }
    int sidebar_w = shimmy_dialog_sidebar_width(m, width);
    Frame f = {.ctx = ctx,
               .m = m,
               .hovered = hovered,
               .layout = layout,
               .rgba = rgba,
               .width = width,
               .height = height,
               .accent = accent_of(m),
               .sidebar_w = sidebar_w,
               .cx = sidebar_w + MARGIN,
               .cw = width - sidebar_w - 2 * MARGIN};

    ShimmyRect content = {sidebar_w, 0, width - sidebar_w, height};
    fill(&f, content, CONTENT_BG);
    if (sidebar_w > 0) {
        draw_sidebar(&f);
    }
    int y = draw_choices(&f, draw_header(&f));
    int status_y = height - FOOTER_H - STATUS_RISE;
    if (m->body) {
        draw_body(&f, y, status_y, body_scroll);
    }
    if (m->status[0]) {
        put_text(&f, (Line){f.cx, status_y, SMALL_PX, m->status_is_error ? ERROR_INK : GOOD_INK, f.cw}, m->status);
    }
    draw_footer(&f);
    return true;
}

/** Tells whether a point lies inside a rectangle. */
static bool inside(ShimmyRect r, int x, int y)
{
    bool across = x >= r.x && x < r.x + r.w;
    bool down = y >= r.y && y < r.y + r.h;
    return across && down;
}

ShimmyDialogHit shimmy_dialog_hit_test(const ShimmyDialogLayout *layout, int x, int y)
{
    ShimmyDialogHit none;
    memset(&none, 0, sizeof none);
    if (!layout) {
        return none;
    }
    for (size_t i = 0; i < layout->hit_count; ++i) {
        const ShimmyDialogHit *h = &layout->hits[i];
        if (inside(h->rect, x, y)) {
            return *h;
        }
    }
    return none;
}
