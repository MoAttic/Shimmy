/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_RENDER_H
#define SHIMMY_RENDER_H

/* PNG and brand icon helpers for every platform, and the Linux software renderer.
 *
 * The PNG and brand icon helpers build everywhere. The renderer (shimmy_render_*, shimmy_draw_*)
 * builds only with the Linux GUI, where text is drawn with FreeType and a Fontconfig sans-serif
 * face. Windows draws with native controls and Segoe UI. */

#include "shimmy/wizard.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SHIMMY_DEFAULT_WIDTH 860
#define SHIMMY_DEFAULT_HEIGHT 560
#define SHIMMY_MAX_HIT_REGIONS 24

/* Wizard content pane: the step title, the divider under it, then the step body. Steps carry no
 * subtitle. On a successful Finish the launch checkbox and the support badge sit these many
 * pixels under the body top. */
#define SHIMMY_RENDER_HEADER_DIVIDER_Y 70
#define SHIMMY_RENDER_BODY_Y 92
#define SHIMMY_RENDER_FINISH_CHECK_DY 40
#define SHIMMY_RENDER_FINISH_BADGE_DY 88

/* ---- PNG and brand icon helpers (every platform) ---- */

/** Decodes a PNG into an RGBA8888 buffer the caller frees with free(). Answers false for a damaged,
 * interlaced or oversized image. */
bool shimmy_png_decode(const uint8_t *png, size_t size, uint8_t **out_rgba, int *out_w, int *out_h);

/** Scales RGBA8888 by area averaging with premultiplied alpha. dst holds dst_w * dst_h * 4 bytes. */
void shimmy_rgba_scale(const uint8_t *src, int src_w, int src_h, uint8_t *dst, int dst_w, int dst_h);

/** Answers the header icon PNG of a descriptor. prefer_game picks game_icon_png before
 * installer_icon_png, otherwise installer_icon_png comes first. NULL when it carries neither. */
const uint8_t *shimmy_brand_icon_png(const ShimmyGameDescriptor *desc, bool prefer_game, size_t *out_size);

/** Decodes the header icon and scales it into out_rgba, size * size * 4 bytes. Answers false when the
 * descriptor has no icon or it does not decode. */
bool shimmy_brand_icon_rgba(const ShimmyGameDescriptor *desc, bool prefer_game, int size, uint8_t *out_rgba);

/* The clickable Ko-fi support badge on the installer Finish and uninstall completion screens. Its
 * PNG is rasterized once from the badge SVG and embedded in the library, so nothing is fetched at
 * run time. It is drawn 1:1 at this size. */
#define SHIMMY_SUPPORT_BADGE_W 197
#define SHIMMY_SUPPORT_BADGE_H 28
/* Accessible name of the badge, the text it shows. */
#define SHIMMY_SUPPORT_BADGE_LABEL "Support me on Ko-fi"

/** Answers the embedded support badge PNG and writes its byte count to out_size when set. */
const uint8_t *shimmy_support_badge_png(size_t *out_size);

/** Decodes the support badge into out_rgba, SHIMMY_SUPPORT_BADGE_W * SHIMMY_SUPPORT_BADGE_H * 4
 * bytes. A hovered badge is darkened for hover feedback. Answers false when it does not decode. */
bool shimmy_support_badge_rgba(bool hovered, uint8_t *out_rgba);

/* ---- Linux software renderer (Linux GUI builds only) ---- */

/** A rectangle in frame pixels. */
typedef struct {
    int x;
    int y;
    int w;
    int h;
} ShimmyRect;

/** The clickable controls of the wizard. */
typedef enum {
    SHIMMY_CTRL_NONE = 0,
    SHIMMY_CTRL_BACK = 1,
    SHIMMY_CTRL_NEXT = 2,
    SHIMMY_CTRL_CANCEL = 3,
    SHIMMY_CTRL_BROWSE_DIR = 4,
    SHIMMY_CTRL_DIR_FIELD = 5,
    SHIMMY_CTRL_TOGGLE_DESKTOP = 6,
    SHIMMY_CTRL_TOGGLE_MENU = 7,
    SHIMMY_CTRL_TOGGLE_PORTABLE = 8,
    SHIMMY_CTRL_TOGGLE_LAUNCH = 9,
    SHIMMY_CTRL_SUPPORT_LINK = 10
} ShimmyControlId;

/** One clickable region of a drawn frame. */
typedef struct {
    ShimmyControlId id;
    ShimmyRect rect;
    bool enabled;
} ShimmyHitRegion;

/** The regions and geometry of a drawn frame. */
typedef struct {
    ShimmyHitRegion regions[SHIMMY_MAX_HIT_REGIONS];
    size_t region_count;
    ShimmyRect sidebar_rect;
    ShimmyRect content_rect;
    ShimmyRect accent_stripe_rect;
    ShimmyRect version_badge_rect;
} ShimmyRenderLayout;

/** The control that is hovered and the one with focus. */
typedef struct {
    ShimmyControlId hovered;
    ShimmyControlId focused;
} ShimmyRenderOptions;

typedef struct ShimmyRenderContext ShimmyRenderContext;

/** Loads the Fontconfig sans-serif face into FreeType. Answers NULL with the cause in err when no
 * face loads. */
ShimmyRenderContext *shimmy_render_create(char *err, size_t err_cap);
/** Frees the font, the icon cache and the context. */
void shimmy_render_destroy(ShimmyRenderContext *ctx);

/** Renders the unified 2-pane wizard into an RGBA8888 buffer (width * height * 4 bytes). */
bool shimmy_render_wizard(ShimmyRenderContext *ctx,
                          const ShimmyWizardState *state,
                          const ShimmyRenderOptions *opts,
                          uint8_t *rgba_out,
                          int width,
                          int height,
                          ShimmyRenderLayout *layout_out);

/** Hit-tests logical coordinates against the layout generated by shimmy_render_wizard. */
ShimmyControlId shimmy_render_hit_test(const ShimmyRenderLayout *layout, int x, int y);

/* Drawing primitives shared with the in-app Linux picker overlay. */
/** Blends a filled rectangle of an 0xAARRGGBB color over the buffer. */
void shimmy_draw_fill_rect(uint8_t *rgba, int buf_w, int buf_h, ShimmyRect r, uint32_t argb);
/** Blends a filled rectangle with rounded corners over the buffer. */
void shimmy_draw_rounded_rect(uint8_t *rgba, int buf_w, int buf_h, ShimmyRect r, int radius, uint32_t argb);
/** Blends a one pixel outline of a rectangle over the buffer. */
void shimmy_draw_stroke_rect(uint8_t *rgba, int buf_w, int buf_h, ShimmyRect r, uint32_t argb);

/** Draws anti-aliased text and answers its advance in pixels. Draws nothing for a NULL ctx. */
int shimmy_draw_text(ShimmyRenderContext *ctx,
                     uint8_t *rgba,
                     int buf_w,
                     int buf_h,
                     int x,
                     int y,
                     int px_size,
                     uint32_t rgb,
                     const char *text,
                     int max_width);

/** Draws the descriptor's header icon into box, or an accent square with the title's first letter
 * when it has none. Answers true when a PNG icon was drawn. */
bool shimmy_draw_brand_icon(ShimmyRenderContext *ctx,
                            uint8_t *rgba,
                            int buf_w,
                            int buf_h,
                            ShimmyRect box,
                            const ShimmyGameDescriptor *desc,
                            bool prefer_game);

/** Draws the support badge 1:1 with its top left at x, y, darkened when hovered. Its clickable
 * rect is x, y, SHIMMY_SUPPORT_BADGE_W, SHIMMY_SUPPORT_BADGE_H. Answers false when it did not
 * decode and nothing was drawn. */
bool shimmy_draw_support_badge(uint8_t *rgba, int buf_w, int buf_h, int x, int y, bool hovered);

#ifdef __cplusplus
}
#endif

#endif
