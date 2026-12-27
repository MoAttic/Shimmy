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

/** Pixel format, text metrics and buffer sizes. */
enum {
    BYTES_PER_PIXEL = 4,
    ALPHA_AT = 3,
    UTF8_LONGEST_TAIL = 3,
    CHANNEL_MAX = 255,
    FONT_PATH_BYTES = 1024,
    MONOGRAM_BYTES = 5,
    BASELINE_NUMERATOR = 4,
    BASELINE_DENOMINATOR = 5,
    SUBPIXELS_PER_PIXEL = 64,
    ASCII_END = 0x80,
    LUMA_RED = 299,
    LUMA_GREEN = 587,
    LUMA_BLUE = 114,
    LUMA_SCALE = 1000,
    LUMA_LIGHT = 160
};

/** The smallest frame and the geometry of the sidebar with its step rail. */
enum {
    MIN_WIDTH = 480,
    MIN_HEIGHT = 360,
    SIDEBAR_MIN = 210,
    SIDEBAR_MAX = 260,
    SIDEBAR_SHARE = 3,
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
    SMALL_PX = 13,
    BODY_PX = 14,
    NOTE_PX = 12,
    LEAD_PX = 16,
    HEADING_PX = 22,
    RAIL_Y = 176,
    RAIL_STEP = 46,
    RAIL_ROW_X = 14,
    RAIL_ROW_RISE = 6,
    RAIL_ROW_INSET = 28,
    RAIL_ROW_H = 36,
    RAIL_ROW_RADIUS = 8,
    RAIL_DOT_X = 26,
    RAIL_DOT = 24,
    RAIL_DOT_RADIUS = 12,
    RAIL_NUMBER_X = 8,
    RAIL_NUMBER_Y = 5,
    RAIL_NUMBER_W = 14,
    RAIL_LABEL_X = 60,
    RAIL_LABEL_Y = 5,
    RAIL_LABEL_INSET = 72
};

/** The geometry of the content pane, its controls and the action bar. */
enum {
    MARGIN = 32,
    HEADING_Y = 32,
    FIELD_Y = 26,
    FIELD_H = 36,
    FIELD_ROOM = 116,
    BROWSE_W = 106,
    FIELD_RADIUS = 6,
    FIELD_PAD = 10,
    VERSION_Y = 78,
    VERSION_H = 48,
    OPTIONS_Y = 144,
    NOTE_STEP = 28,
    CHECK_ROW_H = 28,
    CHECK_STEP = 34,
    CHECK_BOX_Y = 4,
    CHECK_BOX = 18,
    CHECK_RADIUS = 4,
    CHECK_LABEL_X = 28,
    CHECK_LABEL_Y = 5,
    CHECK_LABEL_INSET = 30,
    PERCENT_FULL = 100,
    STAGE_Y = 20,
    STAGE_INSET = 60,
    PERCENT_W = 48,
    TRACK_Y = 52,
    TRACK_H = 20,
    TRACK_RADIUS = 10,
    BANNER_H = 76,
    BANNER_RADIUS = 8,
    BANNER_PAD = 16,
    BANNER_DETAIL_Y = 44,
    BAR_H = 68,
    BUTTON_Y = 16,
    BUTTON_H = 36,
    SMALL_BUTTON_W = 96,
    NEXT_BUTTON_W = 116,
    BUTTON_GAP = 12
};

/** The geometry of buttons, check marks, the version badge and the monogram. */
enum {
    BUTTON_RADIUS = 6,
    BUTTON_CHAR_W = 7,
    BUTTON_MIN_INSET = 8,
    BUTTON_TEXT_INSET = 16,
    BUTTON_HOVER_DARKEN = 18,
    MARK_SHORT_X = 4,
    MARK_SHORT_Y = 9,
    MARK_SHORT_W = 4,
    MARK_JOINT_X = 7,
    MARK_JOINT_Y = 11,
    MARK_LONG_X = 9,
    MARK_LONG_Y = 6,
    MARK_LONG_W = 5,
    MARK_H = 2,
    BADGE_RADIUS = 8,
    BADGE_DOT_X = 14,
    BADGE_DOT_Y = 18,
    BADGE_DOT = 12,
    BADGE_DOT_RADIUS = 6,
    BADGE_TEXT_X = 36,
    BADGE_TEXT_INSET = 48,
    BADGE_WHAT_Y = 8,
    BADGE_VERSIONS_Y = 27,
    WHAT_BYTES = 128,
    VERSIONS_BYTES = 280,
    MONOGRAM_RADIUS = 10,
    MONOGRAM_DX = 7,
    MONOGRAM_DY = 11,
    MONOGRAM_PX = 22,
    MONOGRAM_W = 24,
    VERSION_TEXT_BYTES = 64,
    STEP_NUMBER_BYTES = 16,
    WELCOME_BYTES = 320,
    NOTE_BYTES = 256,
    PERCENT_BYTES = 64,
    SUCCESS_BYTES = 192,
    LAUNCH_BYTES = 160
};

static const uint32_t ALPHA_SHIFT = 24u;
static const uint32_t RED_SHIFT = 16u;
static const uint32_t GREEN_SHIFT = 8u;
static const uint32_t CHANNEL_MASK = 0xFFu;
static const uint32_t RGB_MASK = 0xFFFFFFu;
static const uint32_t OPAQUE = 0xFF000000u;

/* UTF-8 lead and continuation patterns. */
static const uint32_t UTF8_TWO_MASK = 0xE0u;
static const uint32_t UTF8_TWO_MARK = 0xC0u;
static const uint32_t UTF8_THREE_MASK = 0xF0u;
static const uint32_t UTF8_THREE_MARK = 0xE0u;
static const uint32_t UTF8_FOUR_MASK = 0xF8u;
static const uint32_t UTF8_FOUR_MARK = 0xF0u;
static const uint32_t UTF8_TAIL_MASK = 0xC0u;
static const uint32_t UTF8_TAIL_MARK = 0x80u;
static const uint32_t UTF8_TAIL_BITS = 0x3Fu;
static const uint32_t UTF8_TAIL_SHIFT = 6u;
static const uint32_t UTF8_LEAST[4] = {0, 0x80, 0x800, 0x10000};
static const uint32_t LAST_CODEPOINT = 0x10FFFFu;
static const uint32_t SURROGATE_FIRST = 0xD800u;
static const uint32_t SURROGATE_LAST = 0xDFFFu;
static const uint32_t REPLACEMENT = 0xFFFDu;

/* The colors of the wizard, as 0xRRGGBB. */
static const uint32_t DEFAULT_ACCENT = 0x2563EBu;
static const uint32_t DARK_TEXT = 0x111827u;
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
static const uint32_t NOTE_INK = 0x475569u;
static const uint32_t PILL_BG = 0x1E2432u;
static const uint32_t ACTIVE_ROW = 0x1F2636u;
static const uint32_t IDLE_DOT = 0x262E40u;
static const uint32_t DONE_DOT = 0x16A34Au;
static const uint32_t NEUTRAL_BG = 0xEEF2F6u;
static const uint32_t POSITIVE_BG = 0xE7F7EEu;
static const uint32_t POSITIVE_BORDER = 0x86EFACu;
static const uint32_t POSITIVE_INK = 0x14532Du;
static const uint32_t WARNING_BG = 0xFEF3C7u;
static const uint32_t WARNING_BORDER = 0xFCD34Du;
static const uint32_t WARNING_DOT = 0xD97706u;
static const uint32_t WARNING_INK = 0x78350Fu;
static const uint32_t ERROR_BG = 0xFEF2F2u;
static const uint32_t ERROR_BORDER = 0xFCA5A5u;
static const uint32_t ERROR_INK = 0x991B1Bu;
static const uint32_t ERROR_DETAIL = 0x7F1D1Du;

/** The loaded font and the last brand icon. */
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

/** An RGBA8888 buffer and its size. */
typedef struct {
    uint8_t *rgba;
    int w;
    int h;
} Canvas;

/** One color with its opacity. */
typedef struct {
    uint8_t r;
    uint8_t g;
    uint8_t b;
    uint8_t a;
} Rgba;

/** Writes the file of the Fontconfig sans-serif match into out. */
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
    char file[FONT_PATH_BYTES];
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

/** Splits a 0xRRGGBB color and gives it an opacity. */
static inline Rgba rgba_of(uint32_t rgb, uint8_t a)
{
    Rgba color = {(uint8_t)((rgb >> RED_SHIFT) & CHANNEL_MASK), (uint8_t)((rgb >> GREEN_SHIFT) & CHANNEL_MASK),
                  (uint8_t)(rgb & CHANNEL_MASK), a};
    return color;
}

/** Splits a 0xAARRGGBB color. */
static inline Rgba rgba_of_argb(uint32_t argb)
{
    return rgba_of(argb, (uint8_t)((argb >> ALPHA_SHIFT) & CHANNEL_MASK));
}

/** Puts one pixel over the buffer, leaving places outside it alone. */
static inline void blend_pixel(const Canvas *canvas, int x, int y, Rgba color)
{
    if (x < 0 || y < 0 || x >= canvas->w) {
        return;
    }
    if (y >= canvas->h || color.a == 0) {
        return;
    }
    uint8_t *p = canvas->rgba + ((size_t)y * (size_t)canvas->w + (size_t)x) * BYTES_PER_PIXEL;
    if (color.a == CHANNEL_MAX) {
        p[0] = color.r;
        p[1] = color.g;
        p[2] = color.b;
        p[ALPHA_AT] = CHANNEL_MAX;
        return;
    }
    unsigned a = color.a;
    unsigned inv = (unsigned)CHANNEL_MAX - a;
    p[0] = (uint8_t)((color.r * a + p[0] * inv) / (unsigned)CHANNEL_MAX);
    p[1] = (uint8_t)((color.g * a + p[1] * inv) / (unsigned)CHANNEL_MAX);
    p[2] = (uint8_t)((color.b * a + p[2] * inv) / (unsigned)CHANNEL_MAX);
    p[ALPHA_AT] = CHANNEL_MAX;
}

/** Blends an RGBA8888 image of the given size over the buffer at x and y. */
static void blend_image(const Canvas *canvas, int x, int y, const uint8_t *pixels, ShimmyRect size)
{
    for (int dy = 0; dy < size.h; ++dy) {
        for (int dx = 0; dx < size.w; ++dx) {
            const uint8_t *p = pixels + ((size_t)dy * (size_t)size.w + (size_t)dx) * BYTES_PER_PIXEL;
            Rgba color = {p[0], p[1], p[2], p[ALPHA_AT]};
            blend_pixel(canvas, x + dx, y + dy, color);
        }
    }
}

void shimmy_draw_fill_rect(uint8_t *rgba, int buf_w, int buf_h, ShimmyRect r, uint32_t argb)
{
    if (!rgba || r.w <= 0 || r.h <= 0) {
        return;
    }
    Canvas canvas = {rgba, buf_w, buf_h};
    Rgba color = rgba_of_argb(argb);

    int x0 = r.x < 0 ? 0 : r.x;
    int y0 = r.y < 0 ? 0 : r.y;
    int x1 = r.x + r.w > buf_w ? buf_w : r.x + r.w;
    int y1 = r.y + r.h > buf_h ? buf_h : r.y + r.h;

    for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) {
            blend_pixel(&canvas, x, y, color);
        }
    }
}

/** Tells whether a place inside the rectangle falls outside one of its rounded corners. */
static bool cut_by_corner(unsigned dx, unsigned dy, unsigned rad, ShimmyRect r)
{
    unsigned wide = (unsigned)r.w;
    unsigned high = (unsigned)r.h;
    /* The radius is at most half a side, so a pixel is never in two opposite corners. */
    bool left = dx < rad;
    bool top = dy < rad;
    bool beside = left || dx + rad >= wide;
    bool beyond = top || dy + rad >= high;
    if (!beside || !beyond) {
        return false;
    }
    /* The square of a wrapped difference equals the square of the signed one. */
    unsigned ox = dx - (left ? rad - 1u : wide - rad);
    unsigned oy = dy - (top ? rad - 1u : high - rad);
    return ox * ox + oy * oy > rad * rad;
}

/** Draws one row of a rounded rectangle. */
static void rounded_row(const Canvas *canvas, ShimmyRect r, unsigned rad, unsigned dy, Rgba color)
{
    /* A place left of or above the buffer wraps to a large number, so one test covers both edges. */
    unsigned py = (unsigned)r.y + dy;
    if (canvas->h <= 0 || py >= (unsigned)canvas->h) {
        return;
    }
    for (unsigned dx = 0; dx < (unsigned)r.w; ++dx) {
        unsigned px = (unsigned)r.x + dx;
        if (canvas->w <= 0 || px >= (unsigned)canvas->w) {
            continue;
        }
        if (!cut_by_corner(dx, dy, rad, r)) {
            blend_pixel(canvas, (int)px, (int)py, color);
        }
    }
}

#if defined(__GNUC__) && !defined(__clang__)
/** GCC would fold a caller's constant rectangle into the loop below and then report overflow
 * assumptions about arithmetic the source does not hold. The function on its own compiles clean. */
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

    Canvas canvas = {rgba, buf_w, buf_h};
    Rgba color = rgba_of_argb(argb);
    for (unsigned dy = 0; dy < (unsigned)r.h; ++dy) {
        rounded_row(&canvas, r, (unsigned)radius, dy, color);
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

/** Returns how many bytes follow a lead byte, or -1 for a byte that starts no character. */
static int continuation_count(uint32_t lead)
{
    if (lead < ASCII_END) {
        return 0;
    }
    if ((lead & UTF8_TWO_MASK) == UTF8_TWO_MARK) {
        return 1;
    }
    if ((lead & UTF8_THREE_MASK) == UTF8_THREE_MARK) {
        return 2;
    }
    if ((lead & UTF8_FOUR_MASK) == UTF8_FOUR_MARK) {
        return UTF8_LONGEST_TAIL;
    }
    return -1;
}

/** Reads one UTF-8 character and moves *p past it. A byte that starts none reads as U+FFFD. */
static uint32_t next_codepoint(const char **p)
{
    const unsigned char *s = (const unsigned char *)*p;
    int more = continuation_count(s[0]);
    if (more == 0) {
        *p += 1;
        return s[0];
    }
    uint32_t cp = more > 0 ? s[0] & (UTF8_TAIL_BITS >> (unsigned)more) : 0;
    for (int i = 1; i <= more; ++i) {
        if ((s[i] & UTF8_TAIL_MASK) != UTF8_TAIL_MARK) {
            more = -1;
            break;
        }
        cp = (cp << UTF8_TAIL_SHIFT) | (s[i] & UTF8_TAIL_BITS);
    }
    bool invalid = more < 0;
    if (!invalid) {
        bool surrogate = cp >= SURROGATE_FIRST && cp <= SURROGATE_LAST;
        invalid = cp < UTF8_LEAST[more] || cp > LAST_CODEPOINT || surrogate;
    }
    if (invalid) {
        *p += 1;
        return REPLACEMENT;
    }
    *p += more + 1;
    return cp;
}

/** Sets the font to a pixel size, once for a run of draws at that size. */
static bool select_size(ShimmyRenderContext *ctx, int px_size)
{
    if (ctx->ft_loaded_size == px_size) {
        return true;
    }
    if (px_size <= 0 || FT_Set_Pixel_Sizes(ctx->ft_face, 0, (FT_UInt)px_size) != 0) {
        return false;
    }
    ctx->ft_loaded_size = px_size;
    return true;
}

/** Blends the coverage of one rendered glyph in a color. */
static void draw_glyph(const Canvas *canvas, FT_GlyphSlot g, int pen_x, int baseline, Rgba color)
{
    int gx = pen_x + g->bitmap_left;
    int gy = baseline - g->bitmap_top;
    bool gray = g->bitmap.pixel_mode == FT_PIXEL_MODE_GRAY && g->bitmap.pitch >= 0;
    for (unsigned row = 0; gray && row < g->bitmap.rows; ++row) {
        for (unsigned col = 0; col < g->bitmap.width; ++col) {
            uint8_t cov = g->bitmap.buffer[row * (unsigned)g->bitmap.pitch + col];
            if (cov > 0) {
                color.a = cov;
                blend_pixel(canvas, gx + (int)col, gy + (int)row, color);
            }
        }
    }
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
    bool no_target = !ctx || !rgba;
    if (no_target || !text || !text[0]) {
        return 0;
    }
    Canvas canvas = {rgba, buf_w, buf_h};
    Rgba color = rgba_of(rgb, 0);
    if (!select_size(ctx, px_size)) {
        return 0;
    }
    int pen_x = x;
    int baseline = y + (px_size * BASELINE_NUMERATOR) / BASELINE_DENOMINATOR;
    for (const char *p = text; *p;) {
        if (FT_Load_Char(ctx->ft_face, next_codepoint(&p), FT_LOAD_RENDER) != 0) {
            continue;
        }
        FT_GlyphSlot g = ctx->ft_face->glyph;
        int adv = (int)(g->advance.x / SUBPIXELS_PER_PIXEL);
        if (max_width > 0 && (pen_x - x) + adv > max_width) {
            break;
        }
        draw_glyph(&canvas, g, pen_x, baseline, color);
        pen_x += adv;
    }
    return pen_x - x;
}

bool shimmy_draw_support_badge(uint8_t *rgba, int buf_w, int buf_h, int x, int y, bool hovered)
{
    /* The badge decodes once per state and stays for the process: it is the same embedded PNG. */
    static uint8_t pixels[2][SHIMMY_SUPPORT_BADGE_W * SHIMMY_SUPPORT_BADGE_H * BYTES_PER_PIXEL];
    static int decoded[2]; /* 0 not tried, 1 ready, -1 failed. */
    int k = hovered ? 1 : 0;
    if (decoded[k] == 0) {
        decoded[k] = shimmy_support_badge_rgba(hovered, pixels[k]) ? 1 : -1;
    }
    if (decoded[k] < 0 || !rgba) {
        return false;
    }
    Canvas canvas = {rgba, buf_w, buf_h};
    ShimmyRect size = {0, 0, SHIMMY_SUPPORT_BADGE_W, SHIMMY_SUPPORT_BADGE_H};
    blend_image(&canvas, x, y, pixels[k], size);
    return true;
}

/** Answers the icon scaled to size, from the context cache when it holds the same PNG. The caller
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
    uint8_t *px = (uint8_t *)malloc((size_t)size * (size_t)size * BYTES_PER_PIXEL);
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

/** Returns the accent color of a game, or the default one. */
static uint32_t accent_of(const ShimmyGameDescriptor *desc)
{
    if (desc && desc->accent_rgb) {
        return desc->accent_rgb & RGB_MASK;
    }
    return DEFAULT_ACCENT;
}

/** Draws an accent square with the first letter of the title, for a game with no icon. */
static void draw_monogram(ShimmyRenderContext *ctx, const Canvas *canvas, ShimmyRect box,
                          const ShimmyGameDescriptor *desc)
{
    uint32_t accent = accent_of(desc);
    shimmy_draw_rounded_rect(canvas->rgba, canvas->w, canvas->h, box, MONOGRAM_RADIUS, OPAQUE | accent);
    const char *title = shimmy_display_title(desc);
    char mono[MONOGRAM_BYTES] = {0};
    const char *rest = title;
    if (title[0]) {
        next_codepoint(&rest);
    }
    memcpy(mono, title, (size_t)(rest - title));
    mono[0] = (char)((unsigned char)mono[0] < ASCII_END ? toupper((unsigned char)mono[0]) : mono[0]);
    shimmy_draw_text(ctx, canvas->rgba, canvas->w, canvas->h, box.x + box.w / 2 - MONOGRAM_DX,
                     box.y + box.h / 2 - MONOGRAM_DY, MONOGRAM_PX, shimmy_contrast_rgb(accent), mono, MONOGRAM_W);
}

bool shimmy_draw_brand_icon(ShimmyRenderContext *ctx,
                            uint8_t *rgba,
                            int buf_w,
                            int buf_h,
                            ShimmyRect box,
                            const ShimmyGameDescriptor *desc,
                            bool prefer_game)
{
    Canvas canvas = {rgba, buf_w, buf_h};
    int size = box.w < box.h ? box.w : box.h;
    bool owned = false;
    uint8_t *px = size > 0 ? brand_icon_pixels(ctx, desc, prefer_game, size, &owned) : NULL;
    if (!px) {
        draw_monogram(ctx, &canvas, box, desc);
        return false;
    }
    ShimmyRect square = {0, 0, size, size};
    blend_image(&canvas, box.x, box.y, px, square);
    if (owned) {
        free(px);
    }
    return true;
}

/** Records a clickable region while the layout has room. */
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

/** Takes delta off the channel at a shift, down to 0. */
static uint32_t darkened_channel(uint32_t rgb, uint32_t shift, int delta)
{
    int value = (int)((rgb >> shift) & CHANNEL_MASK) - delta;
    return value < 0 ? 0u : (uint32_t)value;
}

uint32_t shimmy_darken_rgb(uint32_t rgb, int delta)
{
    uint32_t r = darkened_channel(rgb, RED_SHIFT, delta);
    uint32_t g = darkened_channel(rgb, GREEN_SHIFT, delta);
    uint32_t b = darkened_channel(rgb, 0u, delta);
    return (r << RED_SHIFT) | (g << GREEN_SHIFT) | b;
}

uint32_t shimmy_contrast_rgb(uint32_t rgb)
{
    int r = (int)((rgb >> RED_SHIFT) & CHANNEL_MASK);
    int g = (int)((rgb >> GREEN_SHIFT) & CHANNEL_MASK);
    int b = (int)(rgb & CHANNEL_MASK);
    int luma = (r * LUMA_RED + g * LUMA_GREEN + b * LUMA_BLUE) / LUMA_SCALE;
    return luma > LUMA_LIGHT ? DARK_TEXT : WHITE;
}

/** Everything the parts of one wizard frame share. */
typedef struct {
    ShimmyRenderContext *ctx;
    Canvas canvas;
    ShimmyRenderLayout *layout;
    const ShimmyWizardState *state;
    uint32_t accent;
    ShimmyControlId hovered;
    ShimmyControlId focused;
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

/** The look and state of one button. */
typedef struct {
    ShimmyRect rect;
    const char *label;
    uint32_t bg;
    uint32_t fg;
    uint32_t border; /* 0 draws no border. */
    bool hovered;
    bool enabled;
} Button;

/** Draws one line of text in the frame. */
static void put_text(const Frame *f, Line line, const char *text)
{
    shimmy_draw_text(f->ctx, f->canvas.rgba, f->canvas.w, f->canvas.h, line.x, line.y, line.px, line.rgb, text,
                     line.max_width);
}

/** Fills a rectangle of the frame with an opaque color. */
static void fill(const Frame *f, ShimmyRect r, uint32_t rgb)
{
    shimmy_draw_fill_rect(f->canvas.rgba, f->canvas.w, f->canvas.h, r, OPAQUE | rgb);
}

/** Fills a rounded rectangle of the frame with an opaque color. */
static void rounded(const Frame *f, ShimmyRect r, int radius, uint32_t rgb)
{
    shimmy_draw_rounded_rect(f->canvas.rgba, f->canvas.w, f->canvas.h, r, radius, OPAQUE | rgb);
}

/** Outlines a rectangle of the frame with an opaque color. */
static void stroke(const Frame *f, ShimmyRect r, uint32_t rgb)
{
    shimmy_draw_stroke_rect(f->canvas.rgba, f->canvas.w, f->canvas.h, r, OPAQUE | rgb);
}

/** Draws a button with its label centered by an estimate of its width. */
static void draw_button(const Frame *f, const Button *b)
{
    uint32_t face = b->hovered ? shimmy_darken_rgb(b->bg, BUTTON_HOVER_DARKEN) : b->bg;
    uint32_t ink = b->fg;
    if (!b->enabled) {
        face = BORDER;
        ink = MUTED;
    }
    ShimmyRect rect = b->rect;
    rounded(f, rect, BUTTON_RADIUS, face);
    if (b->border != 0) {
        stroke(f, rect, b->border);
    }
    int est_w = (int)strlen(b->label) * BUTTON_CHAR_W;
    int inset = (rect.w - est_w) / 2;
    int tx = rect.x + (inset < BUTTON_MIN_INSET ? BUTTON_MIN_INSET : inset);
    put_text(f, (Line){tx, rect.y + (rect.h - BODY_PX) / 2, BODY_PX, ink, rect.w - BUTTON_TEXT_INSET}, b->label);
}

/** Draws the three strokes of a check mark inside its box. */
static void draw_mark(const Frame *f, ShimmyRect box)
{
    ShimmyRect c1 = {box.x + MARK_SHORT_X, box.y + MARK_SHORT_Y, MARK_SHORT_W, MARK_H};
    ShimmyRect c2 = {box.x + MARK_JOINT_X, box.y + MARK_JOINT_Y, MARK_H, MARK_H};
    ShimmyRect c3 = {box.x + MARK_LONG_X, box.y + MARK_LONG_Y, MARK_LONG_W, MARK_H};
    uint32_t mark = shimmy_contrast_rgb(f->accent);
    fill(f, c1, mark);
    fill(f, c2, mark);
    fill(f, c3, mark);
}

/** Draws a check box with its label. */
static void draw_checkbox(const Frame *f, ShimmyRect hit_rect, bool checked, const char *label)
{
    ShimmyRect box = {hit_rect.x, hit_rect.y + CHECK_BOX_Y, CHECK_BOX, CHECK_BOX};
    if (checked) {
        rounded(f, box, CHECK_RADIUS, f->accent);
        draw_mark(f, box);
    } else {
        rounded(f, box, CHECK_RADIUS, WHITE);
        stroke(f, box, SOFT);
    }
    put_text(f,
             (Line){hit_rect.x + CHECK_LABEL_X, hit_rect.y + CHECK_LABEL_Y, BODY_PX, BODY_INK,
                    hit_rect.w - CHECK_LABEL_INSET},
             label);
}

/** The colors of a version badge of one tone. */
typedef struct {
    uint32_t bg;
    uint32_t border;
    uint32_t dot;
    uint32_t text;
} Tone;

/** Returns the badge colors of a version tone. */
static Tone tone_colors(ShimmyTone tone)
{
    if (tone == SHIMMY_TONE_POSITIVE) {
        return (Tone){POSITIVE_BG, POSITIVE_BORDER, DONE_DOT, POSITIVE_INK};
    }
    if (tone == SHIMMY_TONE_WARNING) {
        return (Tone){WARNING_BG, WARNING_BORDER, WARNING_DOT, WARNING_INK};
    }
    return (Tone){NEUTRAL_BG, BORDER, MUTED, SLATE};
}

/** Draws the banner that says what the install does with the version there. */
static void draw_version_badge(const Frame *f, ShimmyRect rect)
{
    Tone tone = tone_colors(f->state->version_summary.tone);

    rounded(f, rect, BADGE_RADIUS, tone.bg);
    stroke(f, rect, tone.border);

    ShimmyRect dot_r = {rect.x + BADGE_DOT_X, rect.y + BADGE_DOT_Y, BADGE_DOT, BADGE_DOT};
    rounded(f, dot_r, BADGE_DOT_RADIUS, tone.dot);

    char what[WHAT_BYTES];
    char versions[VERSIONS_BYTES];
    shimmy_wizard_version_lines(f->state, what, sizeof what, versions, sizeof versions);
    int x = rect.x + BADGE_TEXT_X;
    int room = rect.w - BADGE_TEXT_INSET;
    put_text(f, (Line){x, rect.y + BADGE_WHAT_Y, BODY_PX, tone.text, room}, what);
    put_text(f, (Line){x, rect.y + BADGE_VERSIONS_Y, SMALL_PX, tone.text, room}, versions);
}

/** Draws the two panes and the accent stripe, and records where they are. */
static void draw_panes(const Frame *f)
{
    ShimmyRect sidebar = {0, 0, f->sidebar_w, f->canvas.h};
    ShimmyRect stripe = {0, 0, f->sidebar_w, STRIPE_H};
    ShimmyRect content = {f->sidebar_w, 0, f->canvas.w - f->sidebar_w, f->canvas.h};

    if (f->layout) {
        f->layout->sidebar_rect = sidebar;
        f->layout->accent_stripe_rect = stripe;
        f->layout->content_rect = content;
    }

    fill(f, sidebar, SIDEBAR_BG);
    fill(f, stripe, f->accent);
    fill(f, content, CONTENT_BG);
    ShimmyRect divider = {f->sidebar_w, 0, 1, f->canvas.h};
    fill(f, divider, LINE);
}

/** Draws the brand icon, the game title and the version pill of the sidebar. */
static void draw_brand(const Frame *f)
{
    const ShimmyGameDescriptor *desc = f->state->desc;
    ShimmyRect icon_box = {SIDEBAR_PAD, ICON_Y, ICON_SIZE, ICON_SIZE};
    shimmy_draw_brand_icon(f->ctx, f->canvas.rgba, f->canvas.w, f->canvas.h, icon_box, desc, false);

    put_text(f, (Line){SIDEBAR_PAD, TITLE_Y, TITLE_PX, CONTENT_BG, f->sidebar_w - TITLE_INSET},
             shimmy_display_title(desc));

    char ver_pill[VERSION_TEXT_BYTES];
    shimmy_format_clip(ver_pill, sizeof ver_pill, "v%s", desc->version ? desc->version : "0.0.0");
    ShimmyRect pill_rect = {SIDEBAR_PAD, PILL_Y, f->sidebar_w - 2 * SIDEBAR_PAD, PILL_H};
    rounded(f, pill_rect, PILL_RADIUS, PILL_BG);
    put_text(f,
             (Line){pill_rect.x + PILL_PAD, pill_rect.y + PILL_TEXT_Y, SMALL_PX, BORDER, pill_rect.w - 2 * PILL_PAD},
             ver_pill);
}

/** Draws one step of the progress rail. */
static void draw_rail_row(const Frame *f, int i, int rail_y)
{
    ShimmyWizardStep s = (ShimmyWizardStep)i;
    bool active = (s == f->state->step);
    bool past = i < (int)f->state->step;
    bool finished = f->state->step == SHIMMY_STEP_COMPLETE && f->state->install_succeeded;
    bool done = past || finished;

    uint32_t dot_bg = done ? DONE_DOT : IDLE_DOT;
    uint32_t num_fg = done ? WHITE : SOFT;
    uint32_t step_fg = done ? BORDER : MUTED;
    if (active) {
        ShimmyRect row_bg = {RAIL_ROW_X, rail_y - RAIL_ROW_RISE, f->sidebar_w - RAIL_ROW_INSET, RAIL_ROW_H};
        rounded(f, row_bg, RAIL_ROW_RADIUS, ACTIVE_ROW);
        dot_bg = f->accent;
        num_fg = shimmy_contrast_rgb(f->accent);
        step_fg = WHITE;
    }

    ShimmyRect dot = {RAIL_DOT_X, rail_y, RAIL_DOT, RAIL_DOT};
    rounded(f, dot, RAIL_DOT_RADIUS, dot_bg);

    char num[STEP_NUMBER_BYTES];
    shimmy_format_clip(num, sizeof num, "%d", i + 1);
    put_text(f, (Line){dot.x + RAIL_NUMBER_X, dot.y + RAIL_NUMBER_Y, SMALL_PX, num_fg, RAIL_NUMBER_W}, num);

    put_text(f, (Line){RAIL_LABEL_X, rail_y + RAIL_LABEL_Y, BODY_PX, step_fg, f->sidebar_w - RAIL_LABEL_INSET},
             shimmy_wizard_step_title(s));
}

/** Draws the step title and the divider under it. Steps carry no subtitle. */
static void draw_header(const Frame *f)
{
    put_text(f, (Line){f->cx, HEADING_Y, HEADING_PX, INK, f->cw}, shimmy_wizard_step_title(f->state->step));
    ShimmyRect hdr_div = {f->cx, SHIMMY_RENDER_HEADER_DIVIDER_Y, f->cw, 1};
    fill(f, hdr_div, LINE);
}

/** Draws the one sentence of the Welcome step. */
static void draw_welcome(const Frame *f)
{
    char welcome[WELCOME_BYTES];
    shimmy_wizard_welcome_text(f->state, welcome, sizeof welcome);
    put_text(f, (Line){f->cx, SHIMMY_RENDER_BODY_Y, BODY_PX, BODY_INK, f->cw}, welcome);
}

/** Draws the install folder field and its browse button. */
static void draw_folder(const Frame *f)
{
    int body_y = SHIMMY_RENDER_BODY_Y;
    put_text(f, (Line){f->cx, body_y, BODY_PX, BODY_INK, f->cw}, "Install folder");

    ShimmyRect field = {f->cx, body_y + FIELD_Y, f->cw - FIELD_ROOM, FIELD_H};
    ShimmyRect browse = {f->cx + f->cw - BROWSE_W, body_y + FIELD_Y, BROWSE_W, FIELD_H};
    rounded(f, field, FIELD_RADIUS, WHITE);
    stroke(f, field, f->focused == SHIMMY_CTRL_DIR_FIELD ? f->accent : BORDER);
    put_text(f, (Line){field.x + FIELD_PAD, field.y + FIELD_PAD, SMALL_PX, INK, field.w - 2 * FIELD_PAD},
             f->state->install_dir);
    add_hit(f->layout, SHIMMY_CTRL_DIR_FIELD, field, true);

    Button button = {browse, "Folder...", WHITE, INK, BORDER, f->hovered == SHIMMY_CTRL_BROWSE_DIR, true};
    draw_button(f, &button);
    add_hit(f->layout, SHIMMY_CTRL_BROWSE_DIR, browse, true);
}

/** Lists what an upgrade keeps and returns where the check boxes start. */
static int draw_preserved(const Frame *f)
{
    const ShimmyGameDescriptor *desc = f->state->desc;
    int opt_y = SHIMMY_RENDER_BODY_Y + OPTIONS_Y;
    if (desc->preserved_user_path_count == 0) {
        return opt_y;
    }
    char note[NOTE_BYTES] = "Preserved on upgrade: ";
    for (size_t i = 0; i < desc->preserved_user_path_count; ++i) {
        if (i > 0) {
            strncat(note, ", ", sizeof note - strlen(note) - 1);
        }
        strncat(note, desc->preserved_user_paths[i], sizeof note - strlen(note) - 1);
    }
    put_text(f, (Line){f->cx, opt_y, NOTE_PX, NOTE_INK, f->cw}, note);
    return opt_y + NOTE_STEP;
}

/** Draws the Install Options step. */
static void draw_options(const Frame *f)
{
    draw_folder(f);

    ShimmyRect badge = {f->cx, SHIMMY_RENDER_BODY_Y + VERSION_Y, f->cw, VERSION_H};
    draw_version_badge(f, badge);
    if (f->layout) {
        f->layout->version_badge_rect = badge;
    }

    int opt_y = draw_preserved(f);
    bool standard = !f->state->portable_mode;

    ShimmyRect chk_desk = {f->cx, opt_y, f->cw, CHECK_ROW_H};
    draw_checkbox(f, chk_desk, standard && f->state->create_desktop_shortcut, "Create Desktop shortcut");
    add_hit(f->layout, SHIMMY_CTRL_TOGGLE_DESKTOP, chk_desk, standard);

    ShimmyRect chk_menu = {f->cx, opt_y + CHECK_STEP, f->cw, CHECK_ROW_H};
    draw_checkbox(f, chk_menu, standard && f->state->create_menu_shortcut, "Create Application Menu shortcut");
    add_hit(f->layout, SHIMMY_CTRL_TOGGLE_MENU, chk_menu, standard);

    ShimmyRect chk_portable = {f->cx, opt_y + 2 * CHECK_STEP, f->cw, CHECK_ROW_H};
    draw_checkbox(f, chk_portable, f->state->portable_mode, "Install portable mode");
    add_hit(f->layout, SHIMMY_CTRL_TOGGLE_PORTABLE, chk_portable, true);
}

/** Draws the progress bar of a running install. */
static void draw_progress(const Frame *f)
{
    int body_y = SHIMMY_RENDER_BODY_Y;
    char pct_buf[PERCENT_BYTES];
    int pct = f->state->progress_percent;
    if (pct < 0) {
        pct = 0;
    }
    if (pct > PERCENT_FULL) {
        pct = PERCENT_FULL;
    }
    shimmy_format_clip(pct_buf, sizeof pct_buf, "%d%%", pct);

    put_text(f, (Line){f->cx, body_y + STAGE_Y, BODY_PX, BODY_INK, f->cw - STAGE_INSET},
             f->state->progress_stage[0] ? f->state->progress_stage : "Installing...");
    put_text(f, (Line){f->cx + f->cw - PERCENT_W, body_y + STAGE_Y, BODY_PX, f->accent, PERCENT_W}, pct_buf);

    ShimmyRect track = {f->cx, body_y + TRACK_Y, f->cw, TRACK_H};
    rounded(f, track, TRACK_RADIUS, LINE);
    int fill_w = (f->cw * pct) / PERCENT_FULL;
    if (fill_w > 0) {
        ShimmyRect done = {f->cx, body_y + TRACK_Y, fill_w, TRACK_H};
        rounded(f, done, TRACK_RADIUS, f->accent);
    }
}

/** Draws the success sentence, the launch check box and the support badge under it. */
static void draw_success(const Frame *f, const char *sentence)
{
    int body_y = SHIMMY_RENDER_BODY_Y;
    put_text(f, (Line){f->cx, body_y, LEAD_PX, INK, f->cw}, sentence);

    char launch_lbl[LAUNCH_BYTES];
    shimmy_format_clip(launch_lbl, sizeof launch_lbl, "Launch %s now", shimmy_display_title(f->state->desc));
    ShimmyRect chk_launch = {f->cx, body_y + SHIMMY_RENDER_FINISH_CHECK_DY, f->cw, CHECK_ROW_H};
    draw_checkbox(f, chk_launch, f->state->launch_on_finish, launch_lbl);
    add_hit(f->layout, SHIMMY_CTRL_TOGGLE_LAUNCH, chk_launch, true);

    if (!shimmy_wizard_support_link(f->state)) {
        return;
    }
    ShimmyRect badge = {f->cx, body_y + SHIMMY_RENDER_FINISH_BADGE_DY, SHIMMY_SUPPORT_BADGE_W, SHIMMY_SUPPORT_BADGE_H};
    if (shimmy_draw_support_badge(f->canvas.rgba, f->canvas.w, f->canvas.h, badge.x, badge.y,
                                  f->hovered == SHIMMY_CTRL_SUPPORT_LINK)) {
        add_hit(f->layout, SHIMMY_CTRL_SUPPORT_LINK, badge, true);
    }
}

/** Draws the banner of an install that did not complete. */
static void draw_failure(const Frame *f)
{
    ShimmyRect banner = {f->cx, SHIMMY_RENDER_BODY_Y, f->cw, BANNER_H};
    rounded(f, banner, BANNER_RADIUS, ERROR_BG);
    stroke(f, banner, ERROR_BORDER);
    int x = banner.x + BANNER_PAD;
    int room = banner.w - 2 * BANNER_PAD;
    put_text(f, (Line){x, banner.y + BANNER_PAD, LEAD_PX, ERROR_INK, room}, "Installation did not complete.");
    put_text(f, (Line){x, banner.y + BANNER_DETAIL_Y, SMALL_PX, ERROR_DETAIL, room},
             f->state->error_message[0] ? f->state->error_message : "Unknown error.");
}

/** Draws the body of the current step. */
static void draw_body(const Frame *f)
{
    ShimmyWizardStep step = f->state->step;
    if (step == SHIMMY_STEP_WELCOME) {
        draw_welcome(f);
    } else if (step == SHIMMY_STEP_OPTIONS) {
        draw_options(f);
    } else if (step == SHIMMY_STEP_INSTALL) {
        draw_progress(f);
    } else if (step == SHIMMY_STEP_COMPLETE) {
        char ok_text[SUCCESS_BYTES];
        if (shimmy_wizard_success_text(f->state, ok_text, sizeof ok_text)) {
            draw_success(f, ok_text);
        } else {
            draw_failure(f);
        }
    }
}

/** Draws the Cancel, Back and Next buttons of the bottom bar. */
static void draw_footer(const Frame *f)
{
    int width = f->canvas.w;
    int bar_y = f->canvas.h - BAR_H;
    ShimmyRect bar_div = {f->sidebar_w, bar_y, width - f->sidebar_w, 1};
    fill(f, bar_div, LINE);

    bool cancel_enabled = (f->state->step != SHIMMY_STEP_INSTALL);
    ShimmyRect btn_cancel = {f->cx, bar_y + BUTTON_Y, SMALL_BUTTON_W, BUTTON_H};
    Button cancel = {btn_cancel, "Cancel", WHITE, SLATE, BORDER, f->hovered == SHIMMY_CTRL_CANCEL, cancel_enabled};
    draw_button(f, &cancel);
    add_hit(f->layout, SHIMMY_CTRL_CANCEL, btn_cancel, cancel_enabled);

    bool back_enabled = shimmy_wizard_can_go_back(f->state);
    ShimmyRect btn_back = {width - MARGIN - NEXT_BUTTON_W - BUTTON_GAP - SMALL_BUTTON_W, bar_y + BUTTON_Y,
                           SMALL_BUTTON_W, BUTTON_H};
    Button back = {btn_back, "Back", WHITE, INK, BORDER, f->hovered == SHIMMY_CTRL_BACK, back_enabled};
    draw_button(f, &back);
    add_hit(f->layout, SHIMMY_CTRL_BACK, btn_back, back_enabled);

    const char *next_label = shimmy_wizard_next_label(f->state);

    bool next_enabled = shimmy_wizard_can_go_next(f->state);
    ShimmyRect btn_next = {width - MARGIN - NEXT_BUTTON_W, bar_y + BUTTON_Y, NEXT_BUTTON_W, BUTTON_H};
    Button next = {btn_next, next_label, f->accent, shimmy_contrast_rgb(f->accent), 0,
                   f->hovered == SHIMMY_CTRL_NEXT, next_enabled};
    draw_button(f, &next);
    add_hit(f->layout, SHIMMY_CTRL_NEXT, btn_next, next_enabled);
}

/** Returns the sidebar width for a frame width. */
static int sidebar_width(int width)
{
    int sidebar_w = width / SIDEBAR_SHARE;
    if (sidebar_w > SIDEBAR_MAX) {
        sidebar_w = SIDEBAR_MAX;
    }
    if (sidebar_w < SIDEBAR_MIN) {
        sidebar_w = SIDEBAR_MIN;
    }
    return sidebar_w;
}

bool shimmy_render_wizard(ShimmyRenderContext *ctx,
                          const ShimmyWizardState *state,
                          const ShimmyRenderOptions *opts,
                          uint8_t *rgba_out,
                          int width,
                          int height,
                          ShimmyRenderLayout *layout_out)
{
    bool missing = !state || !state->desc || !rgba_out;
    bool too_small = width < MIN_WIDTH || height < MIN_HEIGHT;
    if (missing || too_small) {
        return false;
    }

    if (layout_out) {
        memset(layout_out, 0, sizeof *layout_out);
    }

    int sidebar_w = sidebar_width(width);
    ShimmyRenderOptions chosen = {SHIMMY_CTRL_NONE, SHIMMY_CTRL_NONE};
    if (opts) {
        chosen = *opts;
    }
    Frame f = {.ctx = ctx,
               .canvas = {rgba_out, width, height},
               .layout = layout_out,
               .state = state,
               .accent = accent_of(state->desc),
               .hovered = chosen.hovered,
               .focused = chosen.focused,
               .sidebar_w = sidebar_w,
               .cx = sidebar_w + MARGIN,
               .cw = width - sidebar_w - 2 * MARGIN};

    draw_panes(&f);
    draw_brand(&f);
    for (int i = 0; i < (int)SHIMMY_STEP_COUNT; ++i) {
        draw_rail_row(&f, i, RAIL_Y + i * RAIL_STEP);
    }
    draw_header(&f);
    draw_body(&f);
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

ShimmyControlId shimmy_render_hit_test(const ShimmyRenderLayout *layout, int x, int y)
{
    if (!layout) {
        return SHIMMY_CTRL_NONE;
    }
    for (size_t i = 0; i < layout->region_count; ++i) {
        const ShimmyHitRegion *hr = &layout->regions[i];
        if (hr->enabled && inside(hr->rect, x, y)) {
            return hr->id;
        }
    }
    return SHIMMY_CTRL_NONE;
}
