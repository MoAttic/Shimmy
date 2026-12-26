/* SPDX-License-Identifier: MIT */
/* Unit tests for the pure C11 UI layout helpers. No SDL. */

#include "shimmy/runtime/ui_layout.h"
#include "must_format.h"

#include <math.h>
#include <stdio.h>

static int g_checks;
static int g_failures;

static void check(int cond, const char *what)
{
    g_checks++;
    if (!cond) {
        g_failures++;
        (void)fprintf(stderr, "FAIL: %s\n", what);
    }
}

static int near(double a, double b, double eps)
{
    return fabs(a - b) <= eps;
}

static int rect_is(ShimmyUiRect r, double x, double y, double w, double h)
{
    return near(r.x, x, 1e-9) && near(r.y, y, 1e-9) && near(r.w, w, 1e-9) && near(r.h, h, 1e-9);
}

static int rect_inside(ShimmyUiRect inner, ShimmyUiRect outer)
{
    return inner.x >= outer.x - 1e-9 && inner.y >= outer.y - 1e-9 &&
           inner.x + inner.w <= outer.x + outer.w + 1e-9 && inner.y + inner.h <= outer.y + outer.h + 1e-9;
}

static void test_hud_first_boot(void)
{
    check(shimmy_ui_hud_first_boot_anchor(3440, 1440) == SHIMMY_UI_HUD_ANCHOR_CENTERED, "21:9 centered");
    check(shimmy_ui_hud_first_boot_anchor(5120, 1440) == SHIMMY_UI_HUD_ANCHOR_CENTERED, "32:9 centered");
    check(shimmy_ui_hud_first_boot_anchor(7680, 1080) == SHIMMY_UI_HUD_ANCHOR_CENTERED, "64:9 centered");
    check(shimmy_ui_hud_first_boot_anchor(1920, 1080) == SHIMMY_UI_HUD_ANCHOR_CORNERS, "16:9 exact is corners");
    check(shimmy_ui_hud_first_boot_anchor(1024, 768) == SHIMMY_UI_HUD_ANCHOR_CORNERS, "4:3 corners");
    check(shimmy_ui_hud_first_boot_anchor(1080, 1920) == SHIMMY_UI_HUD_ANCHOR_CORNERS, "portrait corners");
    check(shimmy_ui_hud_first_boot_anchor(0, 1080) == SHIMMY_UI_HUD_ANCHOR_CORNERS, "zero width corners");
    check(shimmy_ui_hud_first_boot_anchor(1920, 0) == SHIMMY_UI_HUD_ANCHOR_CORNERS, "zero height corners");
    check(shimmy_ui_hud_first_boot_anchor(-5, -5) == SHIMMY_UI_HUD_ANCHOR_CORNERS, "negative corners");
    check(shimmy_ui_hud_first_boot_anchor(1921, 1080) == SHIMMY_UI_HUD_ANCHOR_CENTERED, "just past 16:9 centered");
}

static void test_safe_zone(void)
{
    ShimmyUiRect r;
    check(near(shimmy_ui_safe_zone_clamp(0.05), 0.05, 1e-12), "in range kept");
    check(shimmy_ui_safe_zone_clamp(0.0) == 0.0, "lower bound kept");
    check(near(shimmy_ui_safe_zone_clamp(0.15), 0.15, 1e-12), "upper bound kept");
    check(shimmy_ui_safe_zone_clamp(-0.5) == 0.0, "negative clamps to 0");
    check(near(shimmy_ui_safe_zone_clamp(0.9), 0.15, 1e-12), "large clamps to 0.15");
    check(shimmy_ui_safe_zone_clamp((double)NAN) == 0.0, "NaN is 0");
    check(near(shimmy_ui_safe_zone_clamp((double)INFINITY), 0.15, 1e-12), "inf clamps high");
    check(shimmy_ui_safe_zone_clamp(-(double)INFINITY) == 0.0, "-inf clamps low");

    r = shimmy_ui_safe_zone_rect(0.0);
    check(rect_is(r, 0.0, 0.0, 1.0, 1.0), "no inset is full");
    r = shimmy_ui_safe_zone_rect(0.1);
    check(rect_is(r, 0.1, 0.1, 0.8, 0.8), "10 percent inset");
    r = shimmy_ui_safe_zone_rect(2.0);
    check(rect_is(r, 0.15, 0.15, 0.7, 0.7), "over range clamps to 15 percent");
}

static void test_anchors(void)
{
    ShimmyUiRect area = {0.1, 0.2, 0.8, 0.6};
    ShimmyUiRect r;

    r = shimmy_ui_corner_anchor(area, SHIMMY_UI_CORNER_TOP_LEFT, 0.2, 0.1);
    check(rect_is(r, 0.1, 0.2, 0.2, 0.1), "top left");
    r = shimmy_ui_corner_anchor(area, SHIMMY_UI_CORNER_TOP_RIGHT, 0.2, 0.1);
    check(rect_is(r, 0.7, 0.2, 0.2, 0.1), "top right");
    r = shimmy_ui_corner_anchor(area, SHIMMY_UI_CORNER_BOTTOM_LEFT, 0.2, 0.1);
    check(rect_is(r, 0.1, 0.7, 0.2, 0.1), "bottom left");
    r = shimmy_ui_corner_anchor(area, SHIMMY_UI_CORNER_BOTTOM_RIGHT, 0.2, 0.1);
    check(rect_is(r, 0.7, 0.7, 0.2, 0.1), "bottom right");
    r = shimmy_ui_corner_anchor(area, SHIMMY_UI_CORNER_TOP_LEFT, 5.0, 5.0);
    check(rect_is(r, 0.1, 0.2, 0.8, 0.6), "oversize limited to area");
    /* NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange): the test passes no corner on purpose. */
    r = shimmy_ui_corner_anchor(area, (ShimmyUiCorner)99, 0.2, 0.1);
    check(rect_is(r, 0.0, 0.0, 0.0, 0.0), "unknown corner is empty");
    r = shimmy_ui_corner_anchor(area, SHIMMY_UI_CORNER_TOP_LEFT, -1.0, 0.1);
    check(rect_is(r, 0.0, 0.0, 0.0, 0.0), "negative width is empty");
    r = shimmy_ui_corner_anchor(area, SHIMMY_UI_CORNER_TOP_LEFT, 0.1, (double)NAN);
    check(rect_is(r, 0.0, 0.0, 0.0, 0.0), "NaN height is empty");

    r = shimmy_ui_centered_anchor(area, 0.4, 0.2);
    check(rect_is(r, 0.3, 0.4, 0.4, 0.2), "centered");
    r = shimmy_ui_centered_anchor(area, 9.0, 9.0);
    check(rect_is(r, 0.1, 0.2, 0.8, 0.6), "centered oversize limited");
    r = shimmy_ui_centered_anchor(area, (double)INFINITY, 0.2);
    check(rect_is(r, 0.0, 0.0, 0.0, 0.0), "centered inf width is empty");
    r = shimmy_ui_centered_anchor(area, 0.2, -0.2);
    check(rect_is(r, 0.0, 0.0, 0.0, 0.0), "centered negative height is empty");
}

static void test_transition_guards(void)
{
    check(shimmy_ui_transition_linear(0.25, 1.0, 1.0, 0.0) == 0.25, "linear dt zero");
    check(shimmy_ui_transition_linear(0.25, 1.0, 1.0, -1.0) == 0.25, "linear dt negative");
    check(shimmy_ui_transition_linear(0.25, 1.0, 1.0, (double)NAN) == 0.25, "linear dt NaN");
    check(shimmy_ui_transition_linear(0.25, 1.0, 1.0, (double)INFINITY) == 0.25, "linear dt inf");
    check(shimmy_ui_transition_linear(0.25, 1.0, 0.0, 0.1) == 0.25, "linear rate zero");
    check(shimmy_ui_transition_linear(0.25, 1.0, -2.0, 0.1) == 0.25, "linear rate negative");
    check(shimmy_ui_transition_linear(0.25, 1.0, (double)INFINITY, 0.1) == 0.25, "linear rate inf");
    check(shimmy_ui_transition_linear(0.25, (double)NAN, 1.0, 0.1) == 0.25, "linear target NaN");
    check(shimmy_ui_transition_linear(0.25, (double)INFINITY, 1.0, 0.1) == 0.25, "linear target inf");
    check(shimmy_ui_transition_linear((double)NAN, 1.0, 1.0, 0.1) == 1.0, "linear current NaN snaps to target");

    check(shimmy_ui_transition_damp(0.25, 1.0, 5.0, 0.0) == 0.25, "damp dt zero");
    check(shimmy_ui_transition_damp(0.25, 1.0, 5.0, -0.5) == 0.25, "damp dt negative");
    check(shimmy_ui_transition_damp(0.25, 1.0, 5.0, (double)NAN) == 0.25, "damp dt NaN");
    check(shimmy_ui_transition_damp(0.25, 1.0, 5.0, (double)INFINITY) == 0.25, "damp dt inf");
    check(shimmy_ui_transition_damp(0.25, 1.0, 0.0, 0.1) == 0.25, "damp rate zero");
    check(shimmy_ui_transition_damp(0.25, 1.0, (double)NAN, 0.1) == 0.25, "damp rate NaN");
    check(shimmy_ui_transition_damp(0.25, (double)NAN, 5.0, 0.1) == 0.25, "damp target NaN");
    check(shimmy_ui_transition_damp((double)INFINITY, 1.0, 5.0, 0.1) == 1.0, "damp current inf snaps to target");
}

static void test_transition_math(void)
{
    double v;
    check(near(shimmy_ui_transition_linear(0.0, 1.0, 2.0, 0.25), 0.5, 1e-12), "linear step up");
    check(near(shimmy_ui_transition_linear(1.0, 0.0, 2.0, 0.25), 0.5, 1e-12), "linear step down");
    check(shimmy_ui_transition_linear(0.9, 1.0, 2.0, 0.25) == 1.0, "linear no overshoot up");
    check(shimmy_ui_transition_linear(0.1, 0.0, 2.0, 0.25) == 0.0, "linear no overshoot down");
    check(shimmy_ui_transition_linear(0.5, 0.5, 2.0, 0.25) == 0.5, "linear at target");
    v = shimmy_ui_transition_damp(0.0, 1.0, 3.0, 0.2);
    check(near(v, 1.0 - exp(-0.6), 1e-12), "damp matches closed form");
    check(near(shimmy_ui_transition_damp(1.0, 0.0, 3.0, 0.2), exp(-0.6), 1e-12), "damp downward");
    check(near(shimmy_ui_transition_damp(0.0, 1.0, 3.0, 1e9), 1.0, 1e-12), "damp huge dt reaches target");
}

/* Run one second of frames at the given rate and return the value reached. */
static double run_damp(double hz)
{
    double v = 0.0;
    long frames = (long)hz;
    long i;
    for (i = 0; i < frames; i++) {
        v = shimmy_ui_transition_damp(v, 1.0, 4.0, 1.0 / hz);
    }
    return v;
}

static double run_linear(double hz)
{
    double v = 0.0;
    long frames = (long)hz;
    long i;
    for (i = 0; i < frames; i++) {
        v = shimmy_ui_transition_linear(v, 1.0, 0.5, 1.0 / hz);
    }
    return v;
}

static void test_infinite_hz_convergence(void)
{
    static const double rates[] = {30.0, 60.0, 144.0, 240.0, 1000.0};
    double expected_damp = 1.0 - exp(-4.0);
    size_t i;
    for (i = 0; i < sizeof rates / sizeof rates[0]; i++) {
        char what[64];
        must_format(what, sizeof what, "damp %.0f Hz matches closed form", rates[i]);
        check(near(run_damp(rates[i]), expected_damp, 1e-9), what);
        must_format(what, sizeof what, "linear %.0f Hz reaches 0.5", rates[i]);
        check(near(run_linear(rates[i]), 0.5, 1e-9), what);
    }
    /* A huge frame rate still works because no fixed cap exists. */
    check(near(shimmy_ui_transition_damp(0.0, 1.0, 4.0, 1e-9) * 1e9, 4.0, 1e-6), "1 GHz step is tiny and linear");
}

static void test_stage_invalid(void)
{
    ShimmyUiStageLayout s;
    s.portrait = true;
    check(!shimmy_ui_menu_stage_layout(1920, 1080, 0.0, NULL), "null out fails");
    check(!shimmy_ui_menu_stage_layout(0, 1080, 0.0, &s), "zero width fails");
    check(s.surround.w == 0.0 && !s.portrait, "failure zeroes out");
    check(!shimmy_ui_menu_stage_layout(1920, -1, 0.0, &s), "negative height fails");
}

static void check_stage_basics(const ShimmyUiStageLayout *s, const char *name)
{
    char what[96];
    must_format(what, sizeof what, "%s surround is full surface", name);
    check(rect_is(s->surround, 0.0, 0.0, 1.0, 1.0), what);
    must_format(what, sizeof what, "%s stage inside safe", name);
    check(rect_inside(s->stage, s->safe), what);
    must_format(what, sizeof what, "%s bay inside stage", name);
    check(rect_inside(s->preview_bay, s->stage), what);
    must_format(what, sizeof what, "%s pane inside stage", name);
    check(rect_inside(s->main_pane, s->stage), what);
}

static void test_stage_landscape(void)
{
    ShimmyUiStageLayout s;
    double aspect;

    check(shimmy_ui_menu_stage_layout(1024, 768, 0.0, &s), "4:3 ok");
    check_stage_basics(&s, "4:3");
    check(!s.portrait, "4:3 landscape");
    check(rect_is(s.stage, 0.0, 0.0, 1.0, 1.0), "4:3 stage fills surface");
    check(near(s.preview_bay.x + s.preview_bay.w, s.main_pane.x, 1e-9), "4:3 bay left of pane");

    check(shimmy_ui_menu_stage_layout(1920, 1080, 0.0, &s), "16:9 ok");
    check(rect_is(s.stage, 0.0, 0.0, 1.0, 1.0), "16:9 stage fills surface");

    check(shimmy_ui_menu_stage_layout(3440, 1440, 0.0, &s), "21:9 ok");
    check_stage_basics(&s, "21:9");
    aspect = s.stage.w * 3440.0 / (s.stage.h * 1440.0);
    check(near(aspect, 16.0 / 9.0, 1e-9), "21:9 stage capped at 16:9");
    check(near(s.stage.x * 2.0 + s.stage.w, 1.0, 1e-9), "21:9 stage centered");
    check(s.stage.w < 1.0, "21:9 leaves dark backdrop");

    check(shimmy_ui_menu_stage_layout(7680, 1080, 0.0, &s), "64:9 ok");
    check_stage_basics(&s, "64:9");
    aspect = s.stage.w * 7680.0 / (s.stage.h * 1080.0);
    check(near(aspect, 16.0 / 9.0, 1e-9), "64:9 stage capped at 16:9");
    check(near(s.stage.x * 2.0 + s.stage.w, 1.0, 1e-9), "64:9 stage centered");
    check(s.stage.w < 0.3, "64:9 stage is narrow");

    check(shimmy_ui_menu_stage_layout(1000, 1000, 0.0, &s), "square ok");
    check(!s.portrait, "square is not portrait");
}

static void test_stage_portrait(void)
{
    ShimmyUiStageLayout s;
    check(shimmy_ui_menu_stage_layout(900, 3200, 0.0, &s), "9:32 ok");
    check_stage_basics(&s, "9:32");
    check(s.portrait, "9:32 portrait");
    check(rect_is(s.stage, 0.0, 0.0, 1.0, 1.0), "9:32 stage fills surface");
    check(near(s.preview_bay.y, s.stage.y, 1e-9), "bay on top row");
    check(near(s.preview_bay.w, s.stage.w, 1e-9), "bay spans stage width");
    check(near(s.preview_bay.y + s.preview_bay.h, s.main_pane.y, 1e-9), "pane under bay");
    check(near(s.main_pane.y + s.main_pane.h, s.stage.y + s.stage.h, 1e-9), "pane reaches stage bottom");
}

static void test_stage_high_dpi_and_safe_zone(void)
{
    ShimmyUiStageLayout a, b;
    check(shimmy_ui_menu_stage_layout(7680, 4320, 0.0, &a), "8K ok");
    check(shimmy_ui_menu_stage_layout(1920, 1080, 0.0, &b), "1080p ok");
    check(rect_is(a.stage, b.stage.x, b.stage.y, b.stage.w, b.stage.h), "8K lays out like 1080p");
    check(rect_is(a.main_pane, b.main_pane.x, b.main_pane.y, b.main_pane.w, b.main_pane.h), "8K pane matches");

    check(shimmy_ui_menu_stage_layout(1920, 1080, 0.1, &a), "inset ok");
    check(rect_is(a.safe, 0.1, 0.1, 0.8, 0.8), "inset safe rect");
    check(rect_is(a.stage, 0.1, 0.1, 0.8, 0.8), "inset 16:9 stage fills safe");
    check_stage_basics(&a, "inset");

    check(shimmy_ui_menu_stage_layout(1920, 1080, 0.9, &a), "huge inset ok");
    check(rect_is(a.safe, 0.15, 0.15, 0.7, 0.7), "huge inset clamps to 15 percent");
    check(shimmy_ui_menu_stage_layout(1920, 1080, -1.0, &a), "negative inset ok");
    check(rect_is(a.safe, 0.0, 0.0, 1.0, 1.0), "negative inset clamps to 0");

    check(shimmy_ui_menu_stage_layout(3440, 1440, 0.05, &a), "ultrawide inset ok");
    check_stage_basics(&a, "21:9 inset");
}

static void test_nine_patch(void)
{
    ShimmyUiNinePatch p;
    ShimmyUiRect dest = {0.1, 0.2, 0.6, 0.4};
    double area = 0.0;
    int i;

    check(shimmy_ui_nine_patch(dest, 0.1, 0.05, &p), "nine patch ok");
    check(rect_is(p.region[0], 0.1, 0.2, 0.1, 0.05), "TL corner fixed");
    check(rect_is(p.region[2], 0.6, 0.2, 0.1, 0.05), "TR corner fixed");
    check(rect_is(p.region[6], 0.1, 0.55, 0.1, 0.05), "BL corner fixed");
    check(rect_is(p.region[8], 0.6, 0.55, 0.1, 0.05), "BR corner fixed");
    check(rect_is(p.region[1], 0.2, 0.2, 0.4, 0.05), "top rail stretches on x only");
    check(rect_is(p.region[7], 0.2, 0.55, 0.4, 0.05), "bottom rail stretches on x only");
    check(rect_is(p.region[3], 0.1, 0.25, 0.1, 0.3), "left rail stretches on y only");
    check(rect_is(p.region[5], 0.6, 0.25, 0.1, 0.3), "right rail stretches on y only");
    check(rect_is(p.region[4], 0.2, 0.25, 0.4, 0.3), "center fills");
    for (i = 0; i < 9; i++) {
        area += p.region[i].w * p.region[i].h;
    }
    check(near(area, dest.w * dest.h, 1e-9), "regions tile dest exactly");

    /* Growing dest changes rails and center, never corners. */
    dest.w = 1.2;
    check(shimmy_ui_nine_patch(dest, 0.1, 0.05, &p), "grown ok");
    check(near(p.region[0].w, 0.1, 1e-12) && near(p.region[2].w, 0.1, 1e-12), "corners keep width when grown");
    check(near(p.region[1].w, 1.0, 1e-9), "rail grew");

    dest.w = 0.1;
    dest.h = 0.4;
    check(shimmy_ui_nine_patch(dest, 0.1, 0.05, &p), "narrow ok");
    check(near(p.region[0].w, 0.05, 1e-12) && p.region[1].w == 0.0, "narrow shrinks corners and collapses rail");
    dest.w = 0.6;
    dest.h = 0.04;
    check(shimmy_ui_nine_patch(dest, 0.1, 0.05, &p), "short ok");
    check(near(p.region[0].h, 0.02, 1e-12) && p.region[3].h == 0.0, "short shrinks corners and collapses rail");

    dest.w = 0.6;
    dest.h = 0.4;
    check(!shimmy_ui_nine_patch(dest, 0.1, 0.05, NULL), "null out fails");
    check(!shimmy_ui_nine_patch(dest, -0.1, 0.05, &p), "negative corner w fails");
    check(p.region[4].w == 0.0, "failure zeroes out");
    check(!shimmy_ui_nine_patch(dest, 0.1, (double)NAN, &p), "NaN corner h fails");
    dest.w = 0.0;
    check(!shimmy_ui_nine_patch(dest, 0.1, 0.05, &p), "empty width fails");
    dest.w = 0.6;
    dest.h = -1.0;
    check(!shimmy_ui_nine_patch(dest, 0.1, 0.05, &p), "negative height fails");
    dest.h = (double)INFINITY;
    check(!shimmy_ui_nine_patch(dest, 0.1, 0.05, &p), "inf height fails");
    dest.h = 0.4;
    dest.w = (double)INFINITY;
    check(!shimmy_ui_nine_patch(dest, 0.1, 0.05, &p), "inf width fails");
    dest.w = 0.6;
    dest.x = (double)NAN;
    check(!shimmy_ui_nine_patch(dest, 0.1, 0.05, &p), "NaN x fails");
    dest.x = 0.1;
    dest.y = (double)INFINITY;
    check(!shimmy_ui_nine_patch(dest, 0.1, 0.05, &p), "inf y fails");
}

int main(void)
{
    test_hud_first_boot();
    test_safe_zone();
    test_anchors();
    test_transition_guards();
    test_transition_math();
    test_infinite_hz_convergence();
    test_stage_invalid();
    test_stage_landscape();
    test_stage_portrait();
    test_stage_high_dpi_and_safe_zone();
    test_nine_patch();
    if (g_failures != 0) {
        (void)fprintf(stderr, "%d of %d checks failed\n", g_failures, g_checks);
        return 1;
    }
    printf("%d checks passed\n", g_checks);
    return 0;
}
