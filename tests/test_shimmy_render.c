/* SPDX-License-Identifier: MIT */
#include "shimmy/shimmy.h"
#include "shimmy/desktop.h"
#include "shimmy/render.h"
#include "shimmy/wizard.h"
#include "test_shimmy_png_fixtures.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void check(bool cond, const char *msg)
{
    if (!cond) {
        fprintf(stderr, "FAIL: %s\n", msg);
        exit(1);
    }
}

static uint64_t hash_buffer(const uint8_t *buf, size_t len)
{
    uint64_t h = 1469598103934665603ULL;
    for (size_t i = 0; i < len; ++i) {
        h ^= buf[i];
        h *= 1099511628211ULL;
    }
    return h;
}

static void get_pixel(const uint8_t *rgba, int w, int x, int y, uint8_t out[4])
{
    const uint8_t *p = rgba + ((size_t)y * (size_t)w + (size_t)x) * 4u;
    memcpy(out, p, 4);
}

int main(void)
{
    static const char *const preserved[] = {"saves", "settings.ini"};
    ShimmyGameDescriptor desc = {
        .id = "render-test",
        .title = "Render Test Game",
        .version = "1.4.0",
        .accent_rgb = 0xF04820u,
        .media_label = "ROM image",
        .media_filter = "*.z64;*.iso",
        .preserved_user_paths = preserved,
        .preserved_user_path_count = 2
    };

    const int w = SHIMMY_DEFAULT_WIDTH;
    const int h = SHIMMY_DEFAULT_HEIGHT;
    size_t buf_sz = (size_t)w * (size_t)h * 4u;
    uint8_t *rgba = (uint8_t *)malloc(buf_sz);
    check(rgba != NULL, "allocate RGBA framebuffer");

    char rerr[256] = {0};
    ShimmyRenderContext *ctx = shimmy_render_create(rerr, sizeof rerr);
    if (!ctx)
        fprintf(stderr, "%s\n", rerr);
    check(ctx != NULL, "create render context with the Fontconfig sans-serif face");

    /* FreeType text: proportional advances, anti-aliased coverage, and nothing without a context. */
    {
        memset(rgba, 0xFF, buf_sz);
        int wide = shimmy_draw_text(ctx, rgba, w, h, 10, 10, 20, 0x000000u, "WWWW", 0);
        int thin = shimmy_draw_text(ctx, rgba, w, h, 10, 50, 20, 0x000000u, "iiii", 0);
        check(wide > thin && thin > 0, "glyph advances are proportional");
        bool partial = false;
        for (int y = 10; y < 34 && !partial; ++y)
            for (int x = 10; x < 10 + wide && !partial; ++x) {
                uint8_t p[4];
                get_pixel(rgba, w, x, y, p);
                partial = p[0] > 0x10 && p[0] < 0xF0;
            }
        check(partial, "glyph edges are anti-aliased");
        int plain = shimmy_draw_text(ctx, rgba, w, h, 10, 90, 20, 0x000000u, "Pokemon", 0);
        int accented = shimmy_draw_text(ctx, rgba, w, h, 10, 90, 20, 0x000000u, "Pok\xC3\xA9mon", 0);
        check(plain > 0 && accented == plain, "an accented letter is one character");
        int one_bad = shimmy_draw_text(ctx, rgba, w, h, 10, 90, 20, 0x000000u, "\xEF\xBF\xBD", 0);
        check(shimmy_draw_text(ctx, rgba, w, h, 10, 90, 20, 0x000000u, "\xC3", 0) == one_bad &&
                  shimmy_draw_text(ctx, rgba, w, h, 10, 90, 20, 0x000000u, "\xC0\x80", 0) == 2 * one_bad,
              "broken UTF-8 draws one mark for each bad byte");
        check(shimmy_draw_text(NULL, rgba, w, h, 10, 90, 20, 0x000000u, "W", 0) == 0,
              "a NULL context draws no text");
        check(shimmy_draw_text(ctx, rgba, w, h, 10, 90, 20, 0x000000u, "WWWWWWWW", 30) <= 30,
              "max_width clips the advance");
    }

    ShimmyWizardState st;
    shimmy_wizard_init(&st, &desc);
    snprintf(st.media_path, sizeof st.media_path, "/media/example.z64");
    st.media_valid = true;
    snprintf(st.media_status, sizeof st.media_status, "Verified: North America (US)");
    snprintf(st.install_dir, sizeof st.install_dir, "/players/user/.local/share/render-test");
    snprintf(st.installed_binary_path, sizeof st.installed_binary_path,
             "/players/user/.local/share/render-test/render-test");

    uint64_t step_hashes[SHIMMY_STEP_COUNT];
    ShimmyRenderOptions opts = {SHIMMY_CTRL_NEXT, SHIMMY_CTRL_NONE};

    /* Render all 5 wizard steps headlessly and verify distinctness, 2-pane contrast, and hit regions. */
    for (int i = 0; i < (int)SHIMMY_STEP_COUNT; ++i) {
        st.step = (ShimmyWizardStep)i;
        if (st.step == SHIMMY_STEP_PARSING) {
            snprintf(st.media_path, sizeof st.media_path, "/players/user/render_us.z64");
            shimmy_wizard_parse_reset(&st);
            shimmy_wizard_parse_step(&st);
            shimmy_wizard_parse_step(&st);
        } else if (st.step == SHIMMY_STEP_INSTALL) {
            st.progress_percent = 64;
            snprintf(st.progress_stage, sizeof st.progress_stage, "Extracting assets...");
        } else if (st.step == SHIMMY_STEP_COMPLETE) {
            st.install_succeeded = true;
        }

        ShimmyRenderLayout layout;
        check(shimmy_render_wizard(ctx, &st, &opts, rgba, w, h, &layout), "render step");
        step_hashes[i] = hash_buffer(rgba, buf_sz);

        /* Verify accent stripe RGB at top-left of sidebar */
        uint8_t stripe_px[4];
        get_pixel(rgba, w, 10, 2, stripe_px);
        check(stripe_px[0] == 0xF0 && stripe_px[1] == 0x48 && stripe_px[2] == 0x20,
              "sidebar top accent stripe matches descriptor accent_rgb");

        /* Verify dark left sidebar vs light right content pane */
        uint8_t left_px[4], right_px[4];
        get_pixel(rgba, w, 10, h - 10, left_px);
        get_pixel(rgba, w, w - 10, 10, right_px);
        int left_luma = (left_px[0] + left_px[1] + left_px[2]) / 3;
        int right_luma = (right_px[0] + right_px[1] + right_px[2]) / 3;
        check(left_luma < 45 && right_luma > 230, "left sidebar is dark and right pane is light");

        /* No step subtitle: the band between the title and its divider holds no ink. */
        int sub_ink = 0;
        for (int y = 60; y < SHIMMY_RENDER_HEADER_DIVIDER_Y; ++y)
            for (int x = layout.content_rect.x + 32; x < w - 32; ++x) {
                uint8_t p[4];
                get_pixel(rgba, w, x, y, p);
                if (p[0] != 0xF8 || p[1] != 0xFA || p[2] != 0xFC)
                    sub_ink++;
            }
        check(sub_ink == 0, "no step draws a subtitle under its title");
        uint8_t div_px[4];
        get_pixel(rgba, w, layout.content_rect.x + 40, SHIMMY_RENDER_HEADER_DIVIDER_Y, div_px);
        check(div_px[0] == 0xE2 && div_px[1] == 0xE8 && div_px[2] == 0xF0, "the title divider sits right under the title");

        /* Parsing draws its log lines and one overall bar at the bottom of the body. */
        if (st.step == SHIMMY_STEP_PARSING) {
            int bar_y = h - 68 - 16 - 20 + 10;
            uint8_t track[4], filled[4];
            get_pixel(rgba, w, w - 42, bar_y, track);
            check(track[0] == 0xE2 && track[1] == 0xE8 && track[2] == 0xF0, "a half read ROM leaves the bar track empty");
            while (shimmy_wizard_parse_step(&st)) {
            }
            check(shimmy_render_wizard(ctx, &st, &opts, rgba, w, h, &layout), "render finished parse");
            get_pixel(rgba, w, w - 42, bar_y, filled);
            check(filled[0] == 0xF0 && filled[1] == 0x48 && filled[2] == 0x20, "the finished parse fills the bar");
            bool next_on = false;
            for (size_t r = 0; r < layout.region_count; ++r)
                if (layout.regions[r].id == SHIMMY_CTRL_NEXT && layout.regions[r].enabled)
                    next_on = true;
            check(next_on, "Next opens once the parse is complete");
            shimmy_wizard_parse_reset(&st);
            shimmy_wizard_parse_step(&st);
            shimmy_wizard_parse_step(&st);
        }

        /* Verify hit-test finds interactive controls on interactive steps */
        if (st.step == SHIMMY_STEP_WELCOME) {
            bool found_browse = false;
            for (size_t r = 0; r < layout.region_count; ++r) {
                if (layout.regions[r].id == SHIMMY_CTRL_BROWSE_MEDIA) {
                    int mx = layout.regions[r].rect.x + layout.regions[r].rect.w / 2;
                    int my = layout.regions[r].rect.y + layout.regions[r].rect.h / 2;
                    check(shimmy_render_hit_test(&layout, mx, my) == SHIMMY_CTRL_BROWSE_MEDIA,
                          "hit test finds Browse button");
                    found_browse = true;
                }
            }
            check(found_browse, "Welcome exposes Browse hit region");
        }
        if (st.step == SHIMMY_STEP_OPTIONS) {
            ShimmyRect desk = {0}, menu = {0}, portable = {0};
            for (size_t r = 0; r < layout.region_count; ++r) {
                const ShimmyHitRegion *hit = &layout.regions[r];
                if (hit->id == SHIMMY_CTRL_TOGGLE_DESKTOP) desk = hit->rect;
                if (hit->id == SHIMMY_CTRL_TOGGLE_MENU) menu = hit->rect;
                if (hit->id == SHIMMY_CTRL_TOGGLE_PORTABLE) portable = hit->rect;
            }
            check(desk.h && menu.h && portable.h && desk.y + desk.h <= menu.y &&
                  menu.y + menu.h <= portable.y && portable.y + portable.h <= h,
                  "three distinct option rows fit in Destination");
            check(shimmy_render_hit_test(&layout, portable.x + 5, portable.y + 5) == SHIMMY_CTRL_TOGGLE_PORTABLE,
                  "portable checkbox is clickable");
            st.portable_mode = true;
            check(shimmy_render_wizard(ctx, &st, &opts, rgba, w, h, &layout), "render portable options");
            check(shimmy_render_hit_test(&layout, desk.x + 5, desk.y + 5) == SHIMMY_CTRL_NONE &&
                  shimmy_render_hit_test(&layout, menu.x + 5, menu.y + 5) == SHIMMY_CTRL_NONE,
                  "portable disables both shortcuts");
            st.portable_mode = false;
        }
    }

    for (int i = 0; i < (int)SHIMMY_STEP_COUNT; ++i) {
        for (int j = i + 1; j < (int)SHIMMY_STEP_COUNT; ++j) {
            check(step_hashes[i] != step_hashes[j], "every wizard step renders a distinct framebuffer");
        }
    }

    /* Successful Finish: one sentence, the launch checkbox under it, then the clickable Ko-fi badge
     * image under that. Nothing else shows the badge. */
    {
        st.step = SHIMMY_STEP_COMPLETE;
        st.install_succeeded = true;
        char ok[192];
        check(shimmy_wizard_success_text(&st, ok, sizeof ok) &&
                  strcmp(ok, "Render Test Game has been successfully installed.") == 0,
              "Finish says the game has been successfully installed");
        ShimmyRenderLayout fl;
        check(shimmy_render_wizard(ctx, &st, NULL, rgba, w, h, &fl), "render Finish with the support badge");
        const ShimmyHitRegion *link = NULL;
        const ShimmyHitRegion *launch = NULL;
        size_t link_count = 0;
        for (size_t r = 0; r < fl.region_count; ++r) {
            if (fl.regions[r].id == SHIMMY_CTRL_SUPPORT_LINK) {
                link = &fl.regions[r];
                link_count++;
            }
            if (fl.regions[r].id == SHIMMY_CTRL_TOGGLE_LAUNCH)
                launch = &fl.regions[r];
        }
        check(link_count == 1 && link->enabled, "successful Finish exposes one support badge region");
        check(launch != NULL, "successful Finish keeps the launch checkbox");
        int cx = fl.content_rect.x + 32;
        check(link->rect.x == cx && link->rect.y == SHIMMY_RENDER_BODY_Y + SHIMMY_RENDER_FINISH_BADGE_DY &&
                  link->rect.w == SHIMMY_SUPPORT_BADGE_W && link->rect.h == SHIMMY_SUPPORT_BADGE_H,
              "the badge region is exactly the 197 by 28 badge, left aligned with the content");
        check(launch->rect.y == SHIMMY_RENDER_BODY_Y + SHIMMY_RENDER_FINISH_CHECK_DY &&
                  launch->rect.y + launch->rect.h <= link->rect.y && link->rect.y + link->rect.h < h - 68,
              "the sentence, then the launch checkbox, then the badge, all above the action bar");

        /* The sentence is plain text on the pane: ink in its row, no banner box around it. */
        int text_ink = 0;
        uint8_t px[4];
        for (int y = SHIMMY_RENDER_BODY_Y; y < SHIMMY_RENDER_BODY_Y + 20; ++y)
            for (int x = cx; x < cx + 300; ++x) {
                get_pixel(rgba, w, x, y, px);
                if (px[0] < 0x80 && px[1] < 0x80 && px[2] < 0x80)
                    text_ink++;
            }
        check(text_ink > 40, "the success sentence is drawn in dark text");
        get_pixel(rgba, w, cx + 2, SHIMMY_RENDER_BODY_Y - 4, px);
        check(px[0] == 0xF8 && px[1] == 0xFA && px[2] == 0xFC, "no banner box sits behind the sentence");
        int path_ink = 0;
        for (int y = SHIMMY_RENDER_BODY_Y + 22; y < launch->rect.y; ++y)
            for (int x = cx; x < w - 32; ++x) {
                get_pixel(rgba, w, x, y, px);
                if (px[0] != 0xF8 || px[1] != 0xFA || px[2] != 0xFC)
                    path_ink++;
            }
        check(path_ink == 0, "a line break, not the install path, sits between the sentence and the checkbox");

        /* The badge pixels: the f57873 field to its edges and the white logo and lettering. */
        get_pixel(rgba, w, link->rect.x, link->rect.y, px);
        check(px[0] == 0xF5 && px[1] == 0x78 && px[2] == 0x73, "the badge top left is the f57873 field");
        get_pixel(rgba, w, link->rect.x + link->rect.w - 1, link->rect.y + link->rect.h - 1, px);
        check(px[0] == 0xF5 && px[1] == 0x78 && px[2] == 0x73, "the badge bottom right is the f57873 field");
        get_pixel(rgba, w, link->rect.x - 1, link->rect.y + 10, px);
        check(px[0] == 0xF8 && px[1] == 0xFA && px[2] == 0xFC, "the pane shows just left of the badge");
        int white = 0;
        for (int y = link->rect.y; y < link->rect.y + link->rect.h; ++y)
            for (int x = link->rect.x; x < link->rect.x + link->rect.w; ++x) {
                get_pixel(rgba, w, x, y, px);
                if (px[0] > 0xF0 && px[1] > 0xF0 && px[2] > 0xF0)
                    white++;
            }
        check(white > 150, "the badge carries its white logo and SUPPORT ME ON KO-FI lettering");

        int mx = link->rect.x + link->rect.w / 2;
        int my = link->rect.y + link->rect.h / 2;
        check(shimmy_render_hit_test(&fl, mx, my) == SHIMMY_CTRL_SUPPORT_LINK, "hit test finds the badge");
        check(shimmy_render_hit_test(&fl, link->rect.x - 1, my) != SHIMMY_CTRL_SUPPORT_LINK &&
                  shimmy_render_hit_test(&fl, mx, link->rect.y + link->rect.h) != SHIMMY_CTRL_SUPPORT_LINK,
              "the badge region stops at the badge edges");
        uint64_t plain = hash_buffer(rgba, buf_sz);

        ShimmyRenderOptions hover = {SHIMMY_CTRL_SUPPORT_LINK, SHIMMY_CTRL_NONE};
        check(shimmy_render_wizard(ctx, &st, &hover, rgba, w, h, &fl), "render the hovered badge");
        get_pixel(rgba, w, link->rect.x, link->rect.y, px);
        check(px[0] == 0xF5 * 7 / 8 && px[1] == 0x78 * 7 / 8 && px[2] == 0x73 * 7 / 8,
              "a hovered badge darkens by an eighth");
        check(hash_buffer(rgba, buf_sz) != plain, "hover changes the frame");

        desc.support_url = "https://example.org/a-much-longer-support-page-for-this-port";
        check(shimmy_render_wizard(ctx, &st, NULL, rgba, w, h, &fl), "render support link override");
        check(hash_buffer(rgba, buf_sz) == plain, "a support_url override draws the same badge");
        desc.support_url = NULL;

        st.install_succeeded = false;
        snprintf(st.error_message, sizeof st.error_message, "Disk full.");
        check(shimmy_render_wizard(ctx, &st, NULL, rgba, w, h, &fl), "render failed Finish");
        for (size_t r = 0; r < fl.region_count; ++r)
            check(fl.regions[r].id != SHIMMY_CTRL_SUPPORT_LINK, "a failed Finish has no support link");
        check(!shimmy_wizard_success_text(&st, ok, sizeof ok) && ok[0] == '\0',
              "a failed Finish has no success sentence");
        st.install_succeeded = true;
        st.error_message[0] = '\0';

        st.step = SHIMMY_STEP_OPTIONS;
        check(shimmy_render_wizard(ctx, &st, NULL, rgba, w, h, &fl), "render Install Options");
        for (size_t r = 0; r < fl.region_count; ++r)
            check(fl.regions[r].id != SHIMMY_CTRL_SUPPORT_LINK, "Install Options has no support link");
    }

    /* Header icon: no icon draws the accent square, installer_icon_png draws the real icon, and the
     * sidebar footer carries no library name. */
    {
        st.step = SHIMMY_STEP_WELCOME;
        ShimmyRenderLayout il;
        uint8_t px[4];
        check(shimmy_render_wizard(ctx, &st, NULL, rgba, w, h, &il), "render without an icon");
        get_pixel(rgba, w, 26, 70, px);
        check(px[0] == 0xF0 && px[1] == 0x48 && px[2] == 0x20, "no icon keeps the accent square");
        int footer_ink = 0;
        for (int y = h - 34; y < h - 12; ++y)
            for (int x = 20; x < 240; ++x) {
                get_pixel(rgba, w, x, y, px);
                if (px[0] != 0x14 || px[1] != 0x18 || px[2] != 0x21)
                    footer_ink++;
            }
        check(footer_ink == 0, "the sidebar footer shows no library name");

        desc.installer_icon_png = k_png_teal_icon;
        desc.installer_icon_png_size = sizeof k_png_teal_icon;
        check(shimmy_render_wizard(ctx, &st, NULL, rgba, w, h, &il), "render with installer_icon_png");
        get_pixel(rgba, w, 26, 70, px);
        check(px[0] == 0x14 && px[1] == 0xB8 && px[2] == 0xA6, "installer_icon_png replaces the letter square");
        get_pixel(rgba, w, 48, 52, px);
        check(px[0] == 0x14 && px[1] == 0xB8 && px[2] == 0xA6, "the icon fills the 48 px header box");
        check(shimmy_render_wizard(NULL, &st, NULL, rgba, w, h, &il), "render the icon without a context cache");
        get_pixel(rgba, w, 26, 70, px);
        check(px[1] == 0xB8, "the icon draws without a context cache too");
        desc.installer_icon_png = NULL;
        desc.installer_icon_png_size = 0;
        desc.game_icon_png = k_png_teal_icon;
        desc.game_icon_png_size = sizeof k_png_teal_icon;
        check(shimmy_render_wizard(ctx, &st, NULL, rgba, w, h, &il), "render with only game_icon_png");
        get_pixel(rgba, w, 26, 70, px);
        check(px[1] == 0xB8, "the installer falls back to game_icon_png");
        desc.game_icon_png = NULL;
        desc.game_icon_png_size = 0;
    }

    /* Verify color-coded version badge tones render visibly different colors (Green vs Neutral vs Amber) */
    st.step = SHIMMY_STEP_OPTIONS;
    ShimmyRenderLayout badge_layout;
    uint8_t px_pos[4], px_neu[4], px_warn[4];

    st.version_summary = shimmy_compare_versions("1.0.0", "1.4.0"); /* Positive green */
    check(shimmy_render_wizard(ctx, &st, NULL, rgba, w, h, &badge_layout), "render positive badge");
    get_pixel(rgba, w, badge_layout.version_badge_rect.x + 20, badge_layout.version_badge_rect.y + 24, px_pos);

    st.version_summary = shimmy_compare_versions("1.4.0", "1.4.0"); /* Neutral slate */
    check(shimmy_render_wizard(ctx, &st, NULL, rgba, w, h, &badge_layout), "render neutral badge");
    get_pixel(rgba, w, badge_layout.version_badge_rect.x + 20, badge_layout.version_badge_rect.y + 24, px_neu);

    st.version_summary = shimmy_compare_versions("2.0.0", "1.4.0"); /* Warning amber */
    check(shimmy_render_wizard(ctx, &st, NULL, rgba, w, h, &badge_layout), "render warning badge");
    get_pixel(rgba, w, badge_layout.version_badge_rect.x + 20, badge_layout.version_badge_rect.y + 24, px_warn);

    check(px_pos[1] > px_pos[0] && px_pos[1] > px_pos[2], "positive upgrade badge dot is green");
    check(px_warn[0] > px_warn[1] && px_warn[1] > px_warn[2], "downgrade warning badge dot is amber");
    check(memcmp(px_pos, px_neu, 3) != 0 && memcmp(px_neu, px_warn, 3) != 0,
          "all three version badge tones are visually distinct");

    /* In place first run: the sidebar rail leaves out Install Options, so Complete moves up a slot. */
    {
        ShimmyGameDescriptor in_place_desc = desc;
        in_place_desc.first_run_dir = ".";
        ShimmyWizardState ist;
        shimmy_wizard_init(&ist, &in_place_desc);
        check(ist.in_place, "first_run_dir makes the wizard state in place");
        ShimmyRenderLayout nl, il;
        uint8_t normal_slot4[4], in_slot3[4], in_slot4[4];
        st.step = SHIMMY_STEP_COMPLETE;
        ist.step = SHIMMY_STEP_COMPLETE;
        check(shimmy_render_wizard(ctx, &st, NULL, rgba, w, h, &nl), "render the normal Complete step");
        get_pixel(rgba, w, 18, 176 + 46 * 4 + 12, normal_slot4);
        check(shimmy_render_wizard(ctx, &ist, NULL, rgba, w, h, &il), "render the in place Complete step");
        get_pixel(rgba, w, 18, 176 + 46 * 3 + 12, in_slot3);
        get_pixel(rgba, w, 18, 176 + 46 * 4 + 12, in_slot4);
        check(memcmp(normal_slot4, in_slot3, 3) == 0, "in place Complete takes the fourth rail slot");
        check(memcmp(normal_slot4, in_slot4, 3) != 0, "the fifth rail slot is empty in place");
        shimmy_wizard_destroy(&ist);
    }

    shimmy_wizard_destroy(&st);
    shimmy_render_destroy(ctx);
    free(rgba);
    puts("shimmy_render tests passed.");
    return 0;
}
