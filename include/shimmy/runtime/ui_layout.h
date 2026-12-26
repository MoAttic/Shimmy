/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_RUNTIME_UI_LAYOUT_H
#define SHIMMY_RUNTIME_UI_LAYOUT_H

/* Plain C UI layout math for menus and HUDs. No SDL, no allocation, no global state.
 *
 * Every rect lives in one normalized 0.0 to 1.0 space unless a function says otherwise.
 * The origin is the top left corner of the surface and y grows downward. */

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Widest aspect the menu stage grows to. Wider displays keep a centered 16:9 stage. */
#define SHIMMY_UI_STAGE_MAX_ASPECT (16.0 / 9.0)

/* Largest safe zone inset per side as a fraction of the surface (15 percent). */
#define SHIMMY_UI_SAFE_ZONE_MAX 0.15

/** Axis aligned rectangle. Normalized 0.0 to 1.0 unless the caller says otherwise. */
typedef struct {
    double x; /* Left edge. */
    double y; /* Top edge. */
    double w; /* Width. */
    double h; /* Height. */
} ShimmyUiRect;

/** Explicit HUD anchor setting. There is deliberately no automatic value. */
typedef enum {
    SHIMMY_UI_HUD_ANCHOR_CENTERED = 0, /* HUD sits centered. */
    SHIMMY_UI_HUD_ANCHOR_CORNERS = 1   /* HUD elements sit in the four corners. */
} ShimmyUiHudAnchor;

/** One of the four corners of a rect. */
typedef enum {
    SHIMMY_UI_CORNER_TOP_LEFT = 0,
    SHIMMY_UI_CORNER_TOP_RIGHT = 1,
    SHIMMY_UI_CORNER_BOTTOM_LEFT = 2,
    SHIMMY_UI_CORNER_BOTTOM_RIGHT = 3
} ShimmyUiCorner;

/** Result of the menu stage layout. */
typedef struct {
    ShimmyUiRect surround;     /* Whole surface. Fill it obsidian black before drawing. */
    ShimmyUiRect safe;         /* Surface inset by the safe zone. */
    ShimmyUiRect stage;        /* Menu stage inside safe. At most 16:9, centered. */
    ShimmyUiRect preview_bay;  /* 3D preview bay inside stage. */
    ShimmyUiRect main_pane;    /* Main pane or roster inside stage. */
    bool portrait;             /* True when the surface is taller than wide. */
} ShimmyUiStageLayout;

/** Region count of a 9 slice panel. */
enum { SHIMMY_UI_NINE_PATCH_REGIONS = 9 };

/** The nine regions of a 9 slice panel, row major from the top left. */
typedef struct {
    ShimmyUiRect region[SHIMMY_UI_NINE_PATCH_REGIONS]; /* 0 TL, 1 T rail, 2 TR, 3 L rail, 4 center, 5 R rail, 6 BL, 7 B rail, 8 BR. */
} ShimmyUiNinePatch;

/**
 * Pick the first boot HUD anchor for a display when no settings file exists.
 *
 * @param width_px Display width in pixels.
 * @param height_px Display height in pixels.
 * @return CENTERED when the aspect is wider than 16:9, otherwise CORNERS.
 * @note Persist the result as an explicit setting. Never store an automatic value.
 * @note Non positive sizes return CORNERS.
 */
ShimmyUiHudAnchor shimmy_ui_hud_first_boot_anchor(int width_px, int height_px);

/**
 * Clamp a safe zone inset to the allowed range.
 *
 * @param inset Requested inset per side as a fraction of the surface.
 * @return The inset limited to 0.0 through 0.15.
 * @note NaN returns 0.0. Infinity clamps to the nearest bound.
 */
double shimmy_ui_safe_zone_clamp(double inset);

/**
 * Compute the normalized rect left after the safe zone inset on every side.
 *
 * @param inset Requested inset per side. Clamped with shimmy_ui_safe_zone_clamp.
 * @return Rect from inset to 1.0 minus inset on both axes.
 */
ShimmyUiRect shimmy_ui_safe_zone_rect(double inset);

/**
 * Place a rect of the given size in one corner of an area.
 *
 * @param area Rect that holds the result.
 * @param corner Which corner to hug.
 * @param width Wanted width. Limited to the area width.
 * @param height Wanted height. Limited to the area height.
 * @return The placed rect, or an all zero rect for an unknown corner or a size that is not finite or negative.
 */
ShimmyUiRect shimmy_ui_corner_anchor(ShimmyUiRect area, ShimmyUiCorner corner, double width, double height);

/**
 * Place a rect of the given size at the center of an area.
 *
 * @param area Rect that holds the result.
 * @param width Wanted width. Limited to the area width.
 * @param height Wanted height. Limited to the area height.
 * @return The centered rect, or an all zero rect for a size that is not finite or negative.
 */
ShimmyUiRect shimmy_ui_centered_anchor(ShimmyUiRect area, double width, double height);

/**
 * Move a value toward a target at a constant rate, independent of framerate.
 *
 * @param current Current value.
 * @param target Value to reach.
 * @param rate_per_second Units per second. Must be finite and positive.
 * @param dt_seconds Elapsed time in seconds. Must be finite and positive.
 * @return The new value. It never overshoots the target.
 * @note A bad dt or rate returns current unchanged. A non finite target returns current.
 *       A non finite current returns target. No Hz cap exists, so any dt rate works.
 */
double shimmy_ui_transition_linear(double current, double target, double rate_per_second, double dt_seconds);

/**
 * Ease a value toward a target with exponential damping, independent of framerate.
 *
 * Uses the blend factor 1 - exp(-rate * dt). Many small steps and one large step
 * over the same total time land on the same value.
 *
 * @param current Current value.
 * @param target Value to reach.
 * @param rate Damping rate in 1 per second. Must be finite and positive.
 * @param dt_seconds Elapsed time in seconds. Must be finite and positive.
 * @return The new value, between current and target.
 * @note A bad dt or rate returns current unchanged. A non finite target returns current.
 *       A non finite current returns target. No Hz cap exists.
 */
double shimmy_ui_transition_damp(double current, double target, double rate, double dt_seconds);

/**
 * Lay out the menu stage for a surface.
 *
 * The whole surface is the obsidian black surround. The stage fills the safe zone up to
 * 16:9 and stays centered when the display is wider, such as 21:9 and 64:9. Landscape
 * puts the preview bay left of the main pane. Portrait stacks the preview bay in a top
 * row above the main pane.
 *
 * @param width_px Surface width in pixels.
 * @param height_px Surface height in pixels.
 * @param safe_inset Safe zone inset per side. Clamped with shimmy_ui_safe_zone_clamp.
 * @param out Receives the layout. Zeroed on failure.
 * @return true on success, false for a null out or a non positive size.
 * @note Pixel size only sets the aspect, so 8K high DPI surfaces lay out like any other.
 */
bool shimmy_ui_menu_stage_layout(int width_px, int height_px, double safe_inset, ShimmyUiStageLayout *out);

/**
 * Compute the nine regions of a 9 slice panel.
 *
 * Corners keep their fixed size. Top and bottom rails stretch on x only. Left and right
 * rails stretch on y only. The center fills what is left.
 *
 * @param dest Rect the panel covers.
 * @param corner_w Fixed corner width.
 * @param corner_h Fixed corner height.
 * @param out Receives the nine regions. Zeroed on failure.
 * @return true on success, false for a null out, a negative or non finite corner size, or an empty dest.
 * @note When dest is smaller than two corners on an axis, both corners shrink evenly on that axis
 *       and the rails and center collapse to zero.
 */
bool shimmy_ui_nine_patch(ShimmyUiRect dest, double corner_w, double corner_h, ShimmyUiNinePatch *out);

#ifdef __cplusplus
}
#endif

#endif
