/* SPDX-License-Identifier: MIT */
/* Linux software renderer. Text is drawn with FreeType from the Fontconfig sans-serif face. */
#include "shimmy/render.h"
#include "shimmy_render_internal.h"
#include "shimmy_format.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <ft2build.h>
#include FT_FREETYPE_H
#include <fontconfig/fontconfig.h>

struct ShimmyRenderContext {
    /* The last decoded brand icon, kept so a redraw never decodes it again. */
    const uint8_t *icon_png;
    uint8_t *icon_scaled;
    int icon_size;
    bool icon_ok;
    FT_Library ft_lib;
    FT_Face ft_face;
    int ft_loaded_size;
};

/* Writes the file of the Fontconfig sans-serif match into out. */
static bool match_sans_serif(char *out, size_t out_cap)
{
    bool found = false;
    FcConfig *fc = FcInitLoadConfigAndFonts();
    if (!fc) {
        return false;
    }
    FcPattern *pat = FcNameParse((const FcChar8 *)"sans-serif");
    if (pat) {
        FcConfigSubstitute(fc, pat, FcMatchPattern);
        FcDefaultSubstitute(pat);
        FcResult res = FcResultNoMatch;
        FcPattern *match = FcFontMatch(fc, pat, &res);
        if (match) {
            FcChar8 *file = NULL;
            if (FcPatternGetString(match, FC_FILE, 0, &file) == FcResultMatch && file) {
                int n = snprintf(out, out_cap, "%s", (const char *)file);
                found = n > 0 && (size_t)n < out_cap;
            }
            FcPatternDestroy(match);
        }
        FcPatternDestroy(pat);
    }
    FcConfigDestroy(fc);
    return found;
}

ShimmyRenderContext *shimmy_render_create(char *err, size_t err_cap)
{
    ShimmyRenderContext *ctx = (ShimmyRenderContext *)calloc(1, sizeof *ctx);
    if (!ctx) {
        shimmy_format_clip(err, err_cap, "renderer: out of memory");
        return NULL;
    }
    char file[1024];
    if (FT_Init_FreeType(&ctx->ft_lib) != 0) {
        shimmy_format_clip(err, err_cap, "renderer: FreeType did not initialize");
    } else if (!match_sans_serif(file, sizeof file)) {
        shimmy_format_clip(err, err_cap, "renderer: Fontconfig matched no sans-serif font. Fix: install a sans-serif font such as DejaVu Sans");
    } else if (FT_New_Face(ctx->ft_lib, file, 0, &ctx->ft_face) != 0) {
        shimmy_format_clip(err, err_cap, "renderer: FreeType cannot load %.900s", file);
    } else {
        return ctx;
    }
    shimmy_render_destroy(ctx);
    return NULL;
}

void shimmy_render_destroy(ShimmyRenderContext *ctx)
{
    if (!ctx) {
        return;
    }
    free(ctx->icon_scaled);
    if (ctx->ft_face) {
        FT_Done_Face(ctx->ft_face);
    }
    if (ctx->ft_lib) {
        FT_Done_FreeType(ctx->ft_lib);
    }
    free(ctx);
}

static inline void blend_pixel(uint8_t *rgba, int buf_w, int buf_h, int x, int y,
                               uint8_t r, uint8_t g, uint8_t b, uint8_t a)
{
    if (x < 0 || y < 0 || x >= buf_w || y >= buf_h || a == 0) {
        return;
    }
    uint8_t *p = rgba + ((size_t)y * (size_t)buf_w + (size_t)x) * 4u;
    if (a == 255) {
        p[0] = r;
        p[1] = g;
        p[2] = b;
        p[3] = 255;
        return;
    }
    unsigned inv = 255u - a;
    p[0] = (uint8_t)((r * a + p[0] * inv) / 255u);
    p[1] = (uint8_t)((g * a + p[1] * inv) / 255u);
    p[2] = (uint8_t)((b * a + p[2] * inv) / 255u);
    p[3] = 255;
}

void shimmy_draw_fill_rect(uint8_t *rgba, int buf_w, int buf_h, ShimmyRect r, uint32_t argb)
{
    if (!rgba || r.w <= 0 || r.h <= 0) {
        return;
    }
    uint8_t a = (uint8_t)((argb >> 24) & 0xFFu);
    uint8_t red = (uint8_t)((argb >> 16) & 0xFFu);
    uint8_t grn = (uint8_t)((argb >> 8) & 0xFFu);
    uint8_t blu = (uint8_t)(argb & 0xFFu);

    int x0 = r.x < 0 ? 0 : r.x;
    int y0 = r.y < 0 ? 0 : r.y;
    int x1 = r.x + r.w > buf_w ? buf_w : r.x + r.w;
    int y1 = r.y + r.h > buf_h ? buf_h : r.y + r.h;

    for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) {
            blend_pixel(rgba, buf_w, buf_h, x, y, red, grn, blu, a);
        }
    }
}

/* GCC would fold a caller's constant rectangle into the loop below and then report overflow
 * assumptions about arithmetic the source does not hold. The function on its own compiles clean. */
#if defined(__GNUC__) && !defined(__clang__)
__attribute__((noipa))
#endif
void shimmy_draw_rounded_rect(uint8_t *rgba, int buf_w, int buf_h, ShimmyRect r, int radius, uint32_t argb)
{
    if (!rgba || r.w <= 0 || r.h <= 0) {
        return;
    }
    if (radius <= 0) {
        shimmy_draw_fill_rect(rgba, buf_w, buf_h, r, argb);
        return;
    }
    if (radius > r.w / 2) {
        radius = r.w / 2;
    }
    if (radius > r.h / 2) {
        radius = r.h / 2;
    }

    uint8_t a = (uint8_t)((argb >> 24) & 0xFFu);
    uint8_t red = (uint8_t)((argb >> 16) & 0xFFu);
    uint8_t grn = (uint8_t)((argb >> 8) & 0xFFu);
    uint8_t blu = (uint8_t)(argb & 0xFFu);

    unsigned rad = (unsigned)radius;
    unsigned wide = (unsigned)r.w;
    unsigned high = (unsigned)r.h;
    for (unsigned dy = 0; dy < high; ++dy) {
        /* A place left of or above the buffer wraps to a large number, so one test covers both edges. */
        unsigned py = (unsigned)r.y + dy;
        if (buf_h <= 0 || py >= (unsigned)buf_h) {
            continue;
        }
        for (unsigned dx = 0; dx < wide; ++dx) {
            unsigned px = (unsigned)r.x + dx;
            if (buf_w <= 0 || px >= (unsigned)buf_w) {
                continue;
            }
            /* The radius is at most half a side, so a pixel is never in two opposite corners. */
            bool left = dx < rad;
            bool top = dy < rad;
            if ((left || dx + rad >= wide) && (top || dy + rad >= high)) {
                /* The square of a wrapped difference equals the square of the signed one. */
                unsigned ox = dx - (left ? rad - 1u : wide - rad);
                unsigned oy = dy - (top ? rad - 1u : high - rad);
                if (ox * ox + oy * oy > rad * rad) {
                    continue;
                }
            }
            blend_pixel(rgba, buf_w, buf_h, (int)px, (int)py, red, grn, blu, a);
        }
    }
}

void shimmy_draw_stroke_rect(uint8_t *rgba, int buf_w, int buf_h, ShimmyRect r, uint32_t argb)
{
    if (r.w <= 0 || r.h <= 0) {
        return;
    }
    ShimmyRect top = {r.x, r.y, r.w, 1};
    ShimmyRect bot = {r.x, r.y + r.h - 1, r.w, 1};
    ShimmyRect left = {r.x, r.y, 1, r.h};
    ShimmyRect right = {r.x + r.w - 1, r.y, 1, r.h};
    shimmy_draw_fill_rect(rgba, buf_w, buf_h, top, argb);
    shimmy_draw_fill_rect(rgba, buf_w, buf_h, bot, argb);
    shimmy_draw_fill_rect(rgba, buf_w, buf_h, left, argb);
    shimmy_draw_fill_rect(rgba, buf_w, buf_h, right, argb);
}

/* Reads one UTF-8 character and moves *p past it. A byte that starts none reads as U+FFFD. */
static uint32_t next_codepoint(const char **p)
{
    const unsigned char *s = (const unsigned char *)*p;
    static const uint32_t least[4] = {0, 0x80, 0x800, 0x10000};
    int more = s[0] < 0x80 ? 0 : (s[0] & 0xE0u) == 0xC0u ? 1 : (s[0] & 0xF0u) == 0xE0u ? 2 : (s[0] & 0xF8u) == 0xF0u ? 3 : -1;
    if (more == 0) {
        *p += 1;
        return s[0];
    }
    uint32_t cp = more > 0 ? s[0] & (0x3Fu >> (unsigned)more) : 0;
    for (int i = 1; i <= more; ++i) {
        if ((s[i] & 0xC0u) != 0x80u) {
            more = -1;
            break;
        }
        cp = (cp << 6) | (s[i] & 0x3Fu);
    }
    if (more < 0 || cp < least[more] || cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu)) {
        *p += 1;
        return 0xFFFDu;
    }
    *p += more + 1;
    return cp;
}

int shimmy_draw_text(ShimmyRenderContext *ctx,
                     uint8_t *rgba,
                     int buf_w,
                     int buf_h,
                     int x,
                     int y,
                     int px_size,
                     uint32_t rgb,
                     const char *text,
                     int max_width)
{
    if (!ctx || !rgba || !text || !text[0]) {
        return 0;
    }
    uint8_t red = (uint8_t)((rgb >> 16) & 0xFFu);
    uint8_t grn = (uint8_t)((rgb >> 8) & 0xFFu);
    uint8_t blu = (uint8_t)(rgb & 0xFFu);

    if (ctx->ft_loaded_size != px_size) {
        if (px_size <= 0 || FT_Set_Pixel_Sizes(ctx->ft_face, 0, (FT_UInt)px_size) != 0) {
            return 0;
        }
        ctx->ft_loaded_size = px_size;
    }
    int pen_x = x;
    int baseline = y + (px_size * 4) / 5;
    for (const char *p = text; *p;) {
        if (FT_Load_Char(ctx->ft_face, next_codepoint(&p), FT_LOAD_RENDER) != 0) {
            continue;
        }
        FT_GlyphSlot g = ctx->ft_face->glyph;
        int adv = (int)(g->advance.x / 64);
        if (max_width > 0 && (pen_x - x) + adv > max_width) {
            break;
        }
        int gx = pen_x + g->bitmap_left;
        int gy = baseline - g->bitmap_top;
        bool gray = g->bitmap.pixel_mode == FT_PIXEL_MODE_GRAY && g->bitmap.pitch >= 0;
        for (unsigned row = 0; gray && row < g->bitmap.rows; ++row) {
            for (unsigned col = 0; col < g->bitmap.width; ++col) {
                uint8_t cov = g->bitmap.buffer[row * (unsigned)g->bitmap.pitch + col];
                if (cov > 0) {
                    blend_pixel(rgba, buf_w, buf_h, gx + (int)col, gy + (int)row, red, grn, blu, cov);
                }
            }
        }
        pen_x += adv;
    }
    return pen_x - x;
}

bool shimmy_draw_support_badge(uint8_t *rgba, int buf_w, int buf_h, int x, int y, bool hovered)
{
    /* The badge decodes once per state and stays for the process: it is the same embedded PNG. */
    static uint8_t pixels[2][SHIMMY_SUPPORT_BADGE_W * SHIMMY_SUPPORT_BADGE_H * 4];
    static int decoded[2]; /* 0 not tried, 1 ready, -1 failed. */
    int k = hovered ? 1 : 0;
    if (decoded[k] == 0) {
        decoded[k] = shimmy_support_badge_rgba(hovered, pixels[k]) ? 1 : -1;
    }
    if (decoded[k] < 0 || !rgba) {
        return false;
    }
    for (int dy = 0; dy < SHIMMY_SUPPORT_BADGE_H; ++dy) {
        for (int dx = 0; dx < SHIMMY_SUPPORT_BADGE_W; ++dx) {
            const uint8_t *p = pixels[k] + ((size_t)dy * SHIMMY_SUPPORT_BADGE_W + (size_t)dx) * 4u;
            blend_pixel(rgba, buf_w, buf_h, x + dx, y + dy, p[0], p[1], p[2], p[3]);
        }
    }
    return true;
}

/* Answers the icon scaled to size, from the context cache when it holds the same PNG. The caller
 * frees the answer only when *owned is set. */
static uint8_t *brand_icon_pixels(ShimmyRenderContext *ctx,
                                  const ShimmyGameDescriptor *desc,
                                  bool prefer_game,
                                  int size,
                                  bool *owned)
{
    *owned = false;
    const uint8_t *png = shimmy_brand_icon_png(desc, prefer_game, NULL);
    if (!png) {
        return NULL;
    }
    if (ctx && ctx->icon_png == png && ctx->icon_size == size) {
        return ctx->icon_ok ? ctx->icon_scaled : NULL;
    }
    uint8_t *px = (uint8_t *)malloc((size_t)size * (size_t)size * 4u);
    bool ok = px && shimmy_brand_icon_rgba(desc, prefer_game, size, px);
    if (!ctx) {
        if (!ok) {
            free(px);
            return NULL;
        }
        *owned = true;
        return px;
    }
    free(ctx->icon_scaled);
    ctx->icon_png = png;
    ctx->icon_size = size;
    ctx->icon_ok = ok;
    ctx->icon_scaled = ok ? px : NULL;
    if (!ok) {
        free(px);
    }
    return ctx->icon_scaled;
}

bool shimmy_draw_brand_icon(ShimmyRenderContext *ctx,
                            uint8_t *rgba,
                            int buf_w,
                            int buf_h,
                            ShimmyRect box,
                            const ShimmyGameDescriptor *desc,
                            bool prefer_game)
{
    int size = box.w < box.h ? box.w : box.h;
    bool owned = false;
    uint8_t *px = size > 0 ? brand_icon_pixels(ctx, desc, prefer_game, size, &owned) : NULL;
    if (px) {
        for (int y = 0; y < size; ++y) {
            for (int x = 0; x < size; ++x) {
                const uint8_t *p = px + ((size_t)y * (size_t)size + (size_t)x) * 4u;
                blend_pixel(rgba, buf_w, buf_h, box.x + x, box.y + y, p[0], p[1], p[2], p[3]);
            }
        }
        if (owned) {
            free(px);
        }
        return true;
    }
    uint32_t accent = (desc && desc->accent_rgb) ? (desc->accent_rgb & 0xFFFFFFu) : 0x2563EBu;
    shimmy_draw_rounded_rect(rgba, buf_w, buf_h, box, 10, 0xFF000000u | accent);
    const char *title = shimmy_display_title(desc);
    char mono[5] = {0};
    const char *rest = title;
    if (title[0]) {
        next_codepoint(&rest);
    }
    memcpy(mono, title, (size_t)(rest - title));
    mono[0] = (char)((unsigned char)mono[0] < 0x80 ? toupper((unsigned char)mono[0]) : mono[0]);
    shimmy_draw_text(ctx, rgba, buf_w, buf_h, box.x + box.w / 2 - 7, box.y + box.h / 2 - 11, 22,
                     shimmy_contrast_rgb(accent), mono, 24);
    return false;
}

static void add_hit(ShimmyRenderLayout *layout, ShimmyControlId id, ShimmyRect rect, bool enabled)
{
    if (!layout || layout->region_count >= SHIMMY_MAX_HIT_REGIONS) {
        return;
    }
    layout->regions[layout->region_count].id = id;
    layout->regions[layout->region_count].rect = rect;
    layout->regions[layout->region_count].enabled = enabled;
    layout->region_count++;
}

uint32_t shimmy_darken_rgb(uint32_t rgb, int delta)
{
    int r = (int)((rgb >> 16) & 0xFFu) - delta;
    int g = (int)((rgb >> 8) & 0xFFu) - delta;
    int b = (int)(rgb & 0xFFu) - delta;
    if (r < 0) { r = 0;
    }
    if (g < 0) { g = 0;
    }
    if (b < 0) { b = 0;
    }
    return ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

uint32_t shimmy_contrast_rgb(uint32_t rgb)
{
    int r = (int)((rgb >> 16) & 0xFFu);
    int g = (int)((rgb >> 8) & 0xFFu);
    int b = (int)(rgb & 0xFFu);
    int luma = (r * 299 + g * 587 + b * 114) / 1000;
    return luma > 160 ? 0x111827u : 0xFFFFFFu;
}

static void draw_button(ShimmyRenderContext *ctx,
                        uint8_t *rgba,
                        int w,
                        int h,
                        ShimmyRect rect,
                        const char *label,
                        uint32_t bg_rgb,
                        uint32_t fg_rgb,
                        uint32_t border_rgb,
                        bool hovered,
                        bool enabled)
{
    uint32_t fill = enabled ? (hovered ? shimmy_darken_rgb(bg_rgb, 18) : bg_rgb) : 0xCBD5E1u;
    uint32_t text = enabled ? fg_rgb : 0x64748Bu;
    shimmy_draw_rounded_rect(rgba, w, h, rect, 6, 0xFF000000u | fill);
    if (border_rgb != 0) {
        shimmy_draw_stroke_rect(rgba, w, h, rect, 0xFF000000u | border_rgb);
    }
    int est_w = (int)strlen(label) * 7;
    int inset = (rect.w - est_w) / 2;
    int tx = rect.x + (inset < 8 ? 8 : inset);
    shimmy_draw_text(ctx, rgba, w, h, tx, rect.y + (rect.h - 14) / 2, 14, text, label, rect.w - 16);
}

static void draw_checkbox(ShimmyRenderContext *ctx,
                          uint8_t *rgba,
                          int w,
                          int h,
                          ShimmyRect hit_rect,
                          bool checked,
                          uint32_t accent_rgb,
                          const char *label)
{
    ShimmyRect box = {hit_rect.x, hit_rect.y + 4, 18, 18};
    if (checked) {
        shimmy_draw_rounded_rect(rgba, w, h, box, 4, 0xFF000000u | accent_rgb);
        /* Crisp checkmark glyph */
        ShimmyRect c1 = {box.x + 4, box.y + 9, 4, 2};
        ShimmyRect c2 = {box.x + 7, box.y + 11, 2, 2};
        ShimmyRect c3 = {box.x + 9, box.y + 6, 5, 2};
        uint32_t mark = 0xFF000000u | shimmy_contrast_rgb(accent_rgb);
        shimmy_draw_fill_rect(rgba, w, h, c1, mark);
        shimmy_draw_fill_rect(rgba, w, h, c2, mark);
        shimmy_draw_fill_rect(rgba, w, h, c3, mark);
    } else {
        shimmy_draw_rounded_rect(rgba, w, h, box, 4, 0xFFFFFFFFu);
        shimmy_draw_stroke_rect(rgba, w, h, box, 0xFF94A3B8u);
    }
    shimmy_draw_text(ctx, rgba, w, h, hit_rect.x + 28, hit_rect.y + 5, 14, 0x1E293Bu, label, hit_rect.w - 30);
}

static void draw_version_badge(ShimmyRenderContext *ctx,
                               uint8_t *rgba,
                               int w,
                               int h,
                               ShimmyRect rect,
                               const ShimmyWizardState *state)
{
    uint32_t bg = 0xEEF2F6u;
    uint32_t border = 0xCBD5E1u;
    uint32_t dot = 0x64748Bu;
    uint32_t text = 0x334155u;

    if (state->version_summary.tone == SHIMMY_TONE_POSITIVE) {
        bg = 0xE7F7EEu;
        border = 0x86EFACu;
        dot = 0x16A34Au;
        text = 0x14532Du;
    } else if (state->version_summary.tone == SHIMMY_TONE_WARNING) {
        bg = 0xFEF3C7u;
        border = 0xFCD34Du;
        dot = 0xD97706u;
        text = 0x78350Fu;
    }

    shimmy_draw_rounded_rect(rgba, w, h, rect, 8, 0xFF000000u | bg);
    shimmy_draw_stroke_rect(rgba, w, h, rect, 0xFF000000u | border);

    ShimmyRect dot_r = {rect.x + 14, rect.y + 18, 12, 12};
    shimmy_draw_rounded_rect(rgba, w, h, dot_r, 6, 0xFF000000u | dot);

    char what[128], versions[280];
    shimmy_wizard_version_lines(state, what, sizeof what, versions, sizeof versions);
    shimmy_draw_text(ctx, rgba, w, h, rect.x + 36, rect.y + 8, 14, text, what, rect.w - 48);
    shimmy_draw_text(ctx, rgba, w, h, rect.x + 36, rect.y + 27, 13, text, versions, rect.w - 48);
}

bool shimmy_render_wizard(ShimmyRenderContext *ctx,
                          const ShimmyWizardState *state,
                          const ShimmyRenderOptions *opts,
                          uint8_t *rgba_out,
                          int width,
                          int height,
                          ShimmyRenderLayout *layout_out)
{
    if (!state || !state->desc || !rgba_out || width < 480 || height < 360) {
        return false;
    }

    const ShimmyGameDescriptor *desc = state->desc;
    uint32_t accent = desc->accent_rgb ? (desc->accent_rgb & 0xFFFFFFu) : 0x2563EBu;
    ShimmyControlId hovered = opts ? opts->hovered : SHIMMY_CTRL_NONE;
    ShimmyControlId focused = opts ? opts->focused : SHIMMY_CTRL_NONE;

    if (layout_out) {
        memset(layout_out, 0, sizeof *layout_out);
    }

    int sidebar_w = width / 3;
    if (sidebar_w > 260) {
        sidebar_w = 260;
    }
    if (sidebar_w < 210) {
        sidebar_w = 210;
    }

    ShimmyRect sidebar = {0, 0, sidebar_w, height};
    ShimmyRect stripe = {0, 0, sidebar_w, 6};
    ShimmyRect content = {sidebar_w, 0, width - sidebar_w, height};

    if (layout_out) {
        layout_out->sidebar_rect = sidebar;
        layout_out->accent_stripe_rect = stripe;
        layout_out->content_rect = content;
    }

    /* Left branded dark sidebar */
    shimmy_draw_fill_rect(rgba_out, width, height, sidebar, 0xFF141821u);
    shimmy_draw_fill_rect(rgba_out, width, height, stripe, 0xFF000000u | accent);

    /* Right light content pane */
    shimmy_draw_fill_rect(rgba_out, width, height, content, 0xFFF8FAFCu);
    ShimmyRect divider = {sidebar_w, 0, 1, height};
    shimmy_draw_fill_rect(rgba_out, width, height, divider, 0xFFE2E8F0u);

    /* Brand icon badge + game title + version pill on sidebar */
    ShimmyRect icon_box = {24, 28, 48, 48};
    shimmy_draw_brand_icon(ctx, rgba_out, width, height, icon_box, desc, false);

    const char *title = shimmy_display_title(desc);
    shimmy_draw_text(ctx, rgba_out, width, height, 24, 92, 20, 0xF8FAFCu, title, sidebar_w - 40);

    char ver_pill[64];
    shimmy_format_clip(ver_pill, sizeof ver_pill, "v%s", desc->version ? desc->version : "0.0.0");
    ShimmyRect pill_rect = {24, 122, sidebar_w - 48, 26};
    shimmy_draw_rounded_rect(rgba_out, width, height, pill_rect, 13, 0xFF1E2432u);
    shimmy_draw_text(ctx, rgba_out, width, height, pill_rect.x + 12, pill_rect.y + 6, 13, 0xCBD5E1u,
                     ver_pill, pill_rect.w - 24);

    /* Step progress rail on the sidebar */
    int rail_y = 176;
    for (int i = 0; i < (int)SHIMMY_STEP_COUNT; ++i) {
        ShimmyWizardStep s = (ShimmyWizardStep)i;
        bool active = (s == state->step);
        bool done = (i < (int)state->step) || (state->step == SHIMMY_STEP_COMPLETE && state->install_succeeded);

        if (active) {
            ShimmyRect row_bg = {14, rail_y - 6, sidebar_w - 28, 36};
            shimmy_draw_rounded_rect(rgba_out, width, height, row_bg, 8, 0xFF1F2636u);
        }

        ShimmyRect dot = {26, rail_y, 24, 24};
        uint32_t dot_bg = active ? accent : (done ? 0x16A34Au : 0x262E40u);
        shimmy_draw_rounded_rect(rgba_out, width, height, dot, 12, 0xFF000000u | dot_bg);

        char num[16];
        shimmy_format_clip(num, sizeof num, "%d", i + 1);
        uint32_t num_fg = active ? shimmy_contrast_rgb(accent) : (done ? 0xFFFFFFu : 0x94A3B8u);
        shimmy_draw_text(ctx, rgba_out, width, height, dot.x + 8, dot.y + 5, 13, num_fg, num, 14);

        uint32_t step_fg = active ? 0xFFFFFFu : (done ? 0xCBD5E1u : 0x64748Bu);
        shimmy_draw_text(ctx, rgba_out, width, height, 60, rail_y + 5, 14, step_fg,
                         shimmy_wizard_step_title(s), sidebar_w - 72);
        rail_y += 46;
    }

    /* Right pane header: the step title alone, no subtitle. */
    int cx = sidebar_w + 32;
    int cw = width - sidebar_w - 64;
    shimmy_draw_text(ctx, rgba_out, width, height, cx, 32, 22, 0x0F172Au,
                     shimmy_wizard_step_title(state->step), cw);

    ShimmyRect hdr_div = {cx, SHIMMY_RENDER_HEADER_DIVIDER_Y, cw, 1};
    shimmy_draw_fill_rect(rgba_out, width, height, hdr_div, 0xFFE2E8F0u);

    /* Right pane step content */
    int body_y = SHIMMY_RENDER_BODY_Y;

    if (state->step == SHIMMY_STEP_WELCOME) {
        char welcome[320];
        shimmy_wizard_welcome_text(state, welcome, sizeof welcome);
        shimmy_draw_text(ctx, rgba_out, width, height, cx, body_y, 14, 0x1E293Bu, welcome, cw);
    } else if (state->step == SHIMMY_STEP_OPTIONS) {
        shimmy_draw_text(ctx, rgba_out, width, height, cx, body_y, 14, 0x1E293Bu, "Install folder", cw);

        ShimmyRect field = {cx, body_y + 26, cw - 116, 36};
        ShimmyRect browse = {cx + cw - 106, body_y + 26, 106, 36};
        shimmy_draw_rounded_rect(rgba_out, width, height, field, 6, 0xFFFFFFFFu);
        shimmy_draw_stroke_rect(rgba_out, width, height, field,
                                focused == SHIMMY_CTRL_DIR_FIELD ? (0xFF000000u | accent) : 0xFFCBD5E1u);
        shimmy_draw_text(ctx, rgba_out, width, height, field.x + 10, field.y + 10, 13, 0x0F172Au,
                         state->install_dir, field.w - 20);
        add_hit(layout_out, SHIMMY_CTRL_DIR_FIELD, field, true);

        draw_button(ctx, rgba_out, width, height, browse, "Folder...", 0xFFFFFFu, 0x0F172Au, 0xCBD5E1u,
                    hovered == SHIMMY_CTRL_BROWSE_DIR, true);
        add_hit(layout_out, SHIMMY_CTRL_BROWSE_DIR, browse, true);

        ShimmyRect badge = {cx, body_y + 78, cw, 48};
        draw_version_badge(ctx, rgba_out, width, height, badge, state);
        if (layout_out) {
            layout_out->version_badge_rect = badge;
        }

        int opt_y = body_y + 144;
        if (desc->preserved_user_path_count > 0) {
            char note[256] = "Preserved on upgrade: ";
            for (size_t i = 0; i < desc->preserved_user_path_count; ++i) {
                if (i > 0) {
                    strncat(note, ", ", sizeof note - strlen(note) - 1);
                }
                strncat(note, desc->preserved_user_paths[i], sizeof note - strlen(note) - 1);
            }
            shimmy_draw_text(ctx, rgba_out, width, height, cx, opt_y, 12, 0x475569u, note, cw);
            opt_y += 28;
        }

        ShimmyRect chk_desk = {cx, opt_y, cw, 28};
        draw_checkbox(ctx, rgba_out, width, height, chk_desk, !state->portable_mode && state->create_desktop_shortcut, accent,
                      "Create Desktop shortcut");
        add_hit(layout_out, SHIMMY_CTRL_TOGGLE_DESKTOP, chk_desk, !state->portable_mode);

        ShimmyRect chk_menu = {cx, opt_y + 34, cw, 28};
        draw_checkbox(ctx, rgba_out, width, height, chk_menu, !state->portable_mode && state->create_menu_shortcut, accent,
                      "Create Application Menu shortcut");
        add_hit(layout_out, SHIMMY_CTRL_TOGGLE_MENU, chk_menu, !state->portable_mode);

        ShimmyRect chk_portable = {cx, opt_y + 68, cw, 28};
        draw_checkbox(ctx, rgba_out, width, height, chk_portable, state->portable_mode, accent,
                      "Install portable mode");
        add_hit(layout_out, SHIMMY_CTRL_TOGGLE_PORTABLE, chk_portable, true);
    } else if (state->step == SHIMMY_STEP_INSTALL) {
        char pct_buf[64];
        int pct = state->progress_percent;
        if (pct < 0) { pct = 0;
        }
        if (pct > 100) { pct = 100;
        }
        shimmy_format_clip(pct_buf, sizeof pct_buf, "%d%%", pct);

        shimmy_draw_text(ctx, rgba_out, width, height, cx, body_y + 20, 14, 0x1E293Bu,
                         state->progress_stage[0] ? state->progress_stage : "Installing...", cw - 60);
        shimmy_draw_text(ctx, rgba_out, width, height, cx + cw - 48, body_y + 20, 14, accent, pct_buf, 48);

        ShimmyRect track = {cx, body_y + 52, cw, 20};
        shimmy_draw_rounded_rect(rgba_out, width, height, track, 10, 0xFFE2E8F0u);
        int fill_w = (cw * pct) / 100;
        if (fill_w > 0) {
            ShimmyRect fill = {cx, body_y + 52, fill_w, 20};
            shimmy_draw_rounded_rect(rgba_out, width, height, fill, 10, 0xFF000000u | accent);
        }
    } else if (state->step == SHIMMY_STEP_COMPLETE) {
        ShimmyRect banner = {cx, body_y, cw, 76};
        char ok_text[192];
        if (shimmy_wizard_success_text(state, ok_text, sizeof ok_text)) {
            /* One plain sentence, a line break, the launch checkbox, then the badge under it. */
            shimmy_draw_text(ctx, rgba_out, width, height, cx, body_y, 16, 0x0F172Au, ok_text, cw);

            char launch_lbl[160];
            shimmy_format_clip(launch_lbl, sizeof launch_lbl, "Launch %s now", title);
            ShimmyRect chk_launch = {cx, body_y + SHIMMY_RENDER_FINISH_CHECK_DY, cw, 28};
            draw_checkbox(ctx, rgba_out, width, height, chk_launch, state->launch_on_finish, accent,
                          launch_lbl);
            add_hit(layout_out, SHIMMY_CTRL_TOGGLE_LAUNCH, chk_launch, true);

            if (shimmy_wizard_support_link(state)) {
                ShimmyRect badge = {cx, body_y + SHIMMY_RENDER_FINISH_BADGE_DY, SHIMMY_SUPPORT_BADGE_W,
                                    SHIMMY_SUPPORT_BADGE_H};
                if (shimmy_draw_support_badge(rgba_out, width, height, badge.x, badge.y,
                                              hovered == SHIMMY_CTRL_SUPPORT_LINK)) {
                    add_hit(layout_out, SHIMMY_CTRL_SUPPORT_LINK, badge, true);
                }
            }
        } else {
            shimmy_draw_rounded_rect(rgba_out, width, height, banner, 8, 0xFFFEF2F2u);
            shimmy_draw_stroke_rect(rgba_out, width, height, banner, 0xFFFCA5A5u);
            shimmy_draw_text(ctx, rgba_out, width, height, banner.x + 16, banner.y + 16, 16, 0x991B1Bu,
                             "Installation did not complete.", banner.w - 32);
            shimmy_draw_text(ctx, rgba_out, width, height, banner.x + 16, banner.y + 44, 13, 0x7F1D1Du,
                             state->error_message[0] ? state->error_message : "Unknown error.",
                             banner.w - 32);
        }
    }

    /* Bottom action bar */
    int bar_y = height - 68;
    ShimmyRect bar_div = {sidebar_w, bar_y, width - sidebar_w, 1};
    shimmy_draw_fill_rect(rgba_out, width, height, bar_div, 0xFFE2E8F0u);

    bool cancel_enabled = (state->step != SHIMMY_STEP_INSTALL);
    ShimmyRect btn_cancel = {cx, bar_y + 16, 96, 36};
    draw_button(ctx, rgba_out, width, height, btn_cancel, "Cancel", 0xFFFFFFu, 0x334155u, 0xCBD5E1u,
                hovered == SHIMMY_CTRL_CANCEL, cancel_enabled);
    add_hit(layout_out, SHIMMY_CTRL_CANCEL, btn_cancel, cancel_enabled);

    bool back_enabled = shimmy_wizard_can_go_back(state);
    ShimmyRect btn_back = {width - 32 - 116 - 12 - 96, bar_y + 16, 96, 36};
    draw_button(ctx, rgba_out, width, height, btn_back, "Back", 0xFFFFFFu, 0x0F172Au, 0xCBD5E1u,
                hovered == SHIMMY_CTRL_BACK, back_enabled);
    add_hit(layout_out, SHIMMY_CTRL_BACK, btn_back, back_enabled);

    const char *next_label = shimmy_wizard_next_label(state);

    bool next_enabled = shimmy_wizard_can_go_next(state);
    ShimmyRect btn_next = {width - 32 - 116, bar_y + 16, 116, 36};
    draw_button(ctx, rgba_out, width, height, btn_next, next_label, accent,
                shimmy_contrast_rgb(accent), 0, hovered == SHIMMY_CTRL_NEXT, next_enabled);
    add_hit(layout_out, SHIMMY_CTRL_NEXT, btn_next, next_enabled);

    return true;
}

ShimmyControlId shimmy_render_hit_test(const ShimmyRenderLayout *layout, int x, int y)
{
    if (!layout) {
        return SHIMMY_CTRL_NONE;
    }
    for (size_t i = 0; i < layout->region_count; ++i) {
        const ShimmyHitRegion *hr = &layout->regions[i];
        if (!hr->enabled) {
            continue;
        }
        if (x >= hr->rect.x && x < hr->rect.x + hr->rect.w &&
            y >= hr->rect.y && y < hr->rect.y + hr->rect.h) {
            return hr->id;
        }
    }
    return SHIMMY_CTRL_NONE;
}
