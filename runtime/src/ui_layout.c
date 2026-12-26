/* SPDX-License-Identifier: MIT */
/* Plain C UI layout math. No SDL, no allocation, no global state. */

#include "shimmy/runtime/ui_layout.h"

#include <math.h>
#include <stddef.h>

/* Share of the stage given to the preview bay. */
#define PORTRAIT_BAY_FRACTION 0.30
#define LANDSCAPE_BAY_FRACTION 0.35

/** The widest aspect that still anchors the HUD to the corners, and the slices per axis. */
enum { HUD_WIDE_ASPECT_W = 16, HUD_WIDE_ASPECT_H = 9, NINE_PATCH_SIDE = 3 };

/** Builds a rect from its corner and size. */
static ShimmyUiRect rect_make(double x, double y, double w, double h)
{
    ShimmyUiRect r = {x, y, w, h};
    return r;
}

/** Accepts a finite size that is not negative. */
static bool size_ok(double v)
{
    return isfinite(v) && v >= 0.0;
}

/** Accepts a finite value above zero. */
static bool positive_finite(double v)
{
    return isfinite(v) && v > 0.0;
}

ShimmyUiHudAnchor shimmy_ui_hud_first_boot_anchor(int width_px, int height_px)
{
    if (width_px <= 0 || height_px <= 0) {
        return SHIMMY_UI_HUD_ANCHOR_CORNERS;
    }
    /* width / height > 16 / 9 without a division. */
    if ((long long)width_px * HUD_WIDE_ASPECT_H > (long long)height_px * HUD_WIDE_ASPECT_W) {
        return SHIMMY_UI_HUD_ANCHOR_CENTERED;
    }
    return SHIMMY_UI_HUD_ANCHOR_CORNERS;
}

double shimmy_ui_safe_zone_clamp(double inset)
{
    if (isnan(inset)) {
        return 0.0;
    }
    if (inset < 0.0) {
        return 0.0;
    }
    if (inset > SHIMMY_UI_SAFE_ZONE_MAX) {
        return SHIMMY_UI_SAFE_ZONE_MAX;
    }
    return inset;
}

ShimmyUiRect shimmy_ui_safe_zone_rect(double inset)
{
    double i = shimmy_ui_safe_zone_clamp(inset);
    return rect_make(i, i, 1.0 - 2.0 * i, 1.0 - 2.0 * i);
}

ShimmyUiRect shimmy_ui_corner_anchor(ShimmyUiRect area, ShimmyUiCorner corner, double width, double height)
{
    double w, h, x, y;
    if (!size_ok(width) || !size_ok(height)) {
        return rect_make(0.0, 0.0, 0.0, 0.0);
    }
    w = width > area.w ? area.w : width;
    h = height > area.h ? area.h : height;
    switch (corner) {
    case SHIMMY_UI_CORNER_TOP_LEFT:
        x = area.x;
        y = area.y;
        break;
    case SHIMMY_UI_CORNER_TOP_RIGHT:
        x = area.x + area.w - w;
        y = area.y;
        break;
    case SHIMMY_UI_CORNER_BOTTOM_LEFT:
        x = area.x;
        y = area.y + area.h - h;
        break;
    case SHIMMY_UI_CORNER_BOTTOM_RIGHT:
        x = area.x + area.w - w;
        y = area.y + area.h - h;
        break;
    default:
        return rect_make(0.0, 0.0, 0.0, 0.0);
    }
    return rect_make(x, y, w, h);
}

ShimmyUiRect shimmy_ui_centered_anchor(ShimmyUiRect area, double width, double height)
{
    double w, h;
    if (!size_ok(width) || !size_ok(height)) {
        return rect_make(0.0, 0.0, 0.0, 0.0);
    }
    w = width > area.w ? area.w : width;
    h = height > area.h ? area.h : height;
    return rect_make(area.x + (area.w - w) * 0.5, area.y + (area.h - h) * 0.5, w, h);
}

/** Shared guard for both transitions. Returns true when the caller must return *result. */
static bool transition_guard(double current, double target, double rate, double dt, double *result)
{
    if (!isfinite(target)) {
        *result = current;
        return true;
    }
    if (!isfinite(current)) {
        *result = target;
        return true;
    }
    if (!positive_finite(dt) || !positive_finite(rate)) {
        *result = current;
        return true;
    }
    return false;
}

double shimmy_ui_transition_linear(double current, double target, double rate_per_second, double dt_seconds)
{
    double result, step, delta;
    if (transition_guard(current, target, rate_per_second, dt_seconds, &result)) {
        return result;
    }
    step = rate_per_second * dt_seconds;
    delta = target - current;
    if (delta > step) {
        return current + step;
    }
    if (delta < -step) {
        return current - step;
    }
    return target;
}

double shimmy_ui_transition_damp(double current, double target, double rate, double dt_seconds)
{
    double result;
    if (transition_guard(current, target, rate, dt_seconds, &result)) {
        return result;
    }
    return current + (target - current) * (1.0 - exp(-rate * dt_seconds));
}

bool shimmy_ui_menu_stage_layout(int width_px, int height_px, double safe_inset, ShimmyUiStageLayout *out)
{
    ShimmyUiRect safe, stage;
    double safe_w_px, safe_h_px, stage_w;
    if (out == NULL) {
        return false;
    }
    *out = (ShimmyUiStageLayout){0};
    if (width_px <= 0 || height_px <= 0) {
        return false;
    }

    safe = shimmy_ui_safe_zone_rect(safe_inset);
    safe_w_px = safe.w * (double)width_px;
    safe_h_px = safe.h * (double)height_px;
    stage = safe;
    if (safe_w_px > safe_h_px * SHIMMY_UI_STAGE_MAX_ASPECT) {
        /* Rails stop growing at 16:9. The stage stays centered in the dark backdrop. */
        stage_w = safe_h_px * SHIMMY_UI_STAGE_MAX_ASPECT / (double)width_px;
        stage = rect_make(safe.x + (safe.w - stage_w) * 0.5, safe.y, stage_w, safe.h);
    }

    out->surround = rect_make(0.0, 0.0, 1.0, 1.0);
    out->safe = safe;
    out->stage = stage;
    out->portrait = height_px > width_px;
    if (out->portrait) {
        double bay_h = stage.h * PORTRAIT_BAY_FRACTION;
        out->preview_bay = rect_make(stage.x, stage.y, stage.w, bay_h);
        out->main_pane = rect_make(stage.x, stage.y + bay_h, stage.w, stage.h - bay_h);
    } else {
        double bay_w = stage.w * LANDSCAPE_BAY_FRACTION;
        out->preview_bay = rect_make(stage.x, stage.y, bay_w, stage.h);
        out->main_pane = rect_make(stage.x + bay_w, stage.y, stage.w - bay_w, stage.h);
    }
    return true;
}

bool shimmy_ui_nine_patch(ShimmyUiRect dest, double corner_w, double corner_h, ShimmyUiNinePatch *out)
{
    double cw, ch, rail_w, rail_h;
    double xs[NINE_PATCH_SIDE], ws[NINE_PATCH_SIDE], ys[NINE_PATCH_SIDE], hs[NINE_PATCH_SIDE];
    int row, col;
    if (out == NULL) {
        return false;
    }
    *out = (ShimmyUiNinePatch){0};
    bool corners_ok = size_ok(corner_w) && size_ok(corner_h);
    bool origin_ok = isfinite(dest.x) && isfinite(dest.y);
    bool extent_ok = positive_finite(dest.w) && positive_finite(dest.h);
    if (!corners_ok || !origin_ok || !extent_ok) {
        return false;
    }

    cw = corner_w;
    rail_w = dest.w - 2.0 * cw;
    if (rail_w < 0.0) {
        cw = dest.w * 0.5;
        rail_w = 0.0;
    }
    ch = corner_h;
    rail_h = dest.h - 2.0 * ch;
    if (rail_h < 0.0) {
        ch = dest.h * 0.5;
        rail_h = 0.0;
    }

    xs[0] = dest.x;
    ws[0] = cw;
    xs[1] = dest.x + cw;
    ws[1] = rail_w;
    xs[2] = dest.x + cw + rail_w;
    ws[2] = cw;
    ys[0] = dest.y;
    hs[0] = ch;
    ys[1] = dest.y + ch;
    hs[1] = rail_h;
    ys[2] = dest.y + ch + rail_h;
    hs[2] = ch;
    for (row = 0; row < NINE_PATCH_SIDE; row++) {
        for (col = 0; col < NINE_PATCH_SIDE; col++) {
            out->region[row * NINE_PATCH_SIDE + col] = rect_make(xs[col], ys[row], ws[col], hs[row]);
        }
    }
    return true;
}
