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
    snprintf(st.install_dir, sizeof st.install_dir, "/home/user/.local/share/render-test");
    snprintf(st.installed_binary_path, sizeof st.installed_binary_path,
             "/home/user/.local/share/render-test/render-test");

    uint64_t step_hashes[SHIMMY_STEP_COUNT];
    ShimmyRenderOptions opts = {SHIMMY_CTRL_NEXT, SHIMMY_CTRL_NONE};

    /* Render all 5 wizard steps headlessly and verify distinctness, 2-pane contrast, and hit regions. */
    for (int i = 0; i < (int)SHIMMY_STEP_COUNT; ++i) {
        st.step = (ShimmyWizardStep)i;
        if (st.step == SHIMMY_STEP_INSTALLING) {
            st.progress_percent = 64;
            snprintf(st.progress_stage, sizeof st.progress_stage, "Extracting assets...");
        } else if (st.step == SHIMMY_STEP_FINISH) {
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

        /* Verify hit-test finds interactive controls on interactive steps */
        if (st.step == SHIMMY_STEP_SELECT_MEDIA) {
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
            check(found_browse, "Select Media exposes Browse hit region");
        }
        if (st.step == SHIMMY_STEP_DESTINATION) {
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

    /* Support link: a successful Finish draws a clickable underlined link, nothing else does. */
    {
        st.step = SHIMMY_STEP_FINISH;
        st.install_succeeded = true;
        ShimmyRenderLayout fl;
        check(shimmy_render_wizard(ctx, &st, NULL, rgba, w, h, &fl), "render Finish with support link");
        const ShimmyHitRegion *link = NULL;
        size_t link_count = 0;
        for (size_t r = 0; r < fl.region_count; ++r) {
            if (fl.regions[r].id == SHIMMY_CTRL_SUPPORT_LINK) {
                link = &fl.regions[r];
                link_count++;
            }
        }
        check(link_count == 1 && link->enabled, "successful Finish exposes one support link region");
        check(link->rect.x >= fl.content_rect.x && link->rect.x + link->rect.w <= w &&
                  link->rect.y + link->rect.h < h - 68,
              "the support link sits in the content pane above the action bar");
        check(link->rect.w > 60 && link->rect.h >= 20, "the support link is big enough to click");
        int mx = link->rect.x + link->rect.w / 2;
        int my = link->rect.y + link->rect.h / 2;
        check(shimmy_render_hit_test(&fl, mx, my) == SHIMMY_CTRL_SUPPORT_LINK, "hit test finds the support link");
        check(shimmy_render_hit_test(&fl, link->rect.x - 30, my) != SHIMMY_CTRL_SUPPORT_LINK,
              "the support link stops at its text");

        /* The underline row carries the link color. */
        int ux = link->rect.x + 4 + 2;
        int uy = link->rect.y + 5 + 14 + 1;
        uint8_t upx[4];
        get_pixel(rgba, w, ux, uy, upx);
        check(upx[0] == ((SHIMMY_LINK_RGB >> 16) & 0xFF) && upx[1] == ((SHIMMY_LINK_RGB >> 8) & 0xFF) &&
                  upx[2] == (SHIMMY_LINK_RGB & 0xFF),
              "the support link is underlined in the link color");
        uint64_t plain = hash_buffer(rgba, buf_sz);
        int plain_w = link->rect.w;

        ShimmyRenderOptions hover = {SHIMMY_CTRL_SUPPORT_LINK, SHIMMY_CTRL_NONE};
        check(shimmy_render_wizard(ctx, &st, &hover, rgba, w, h, &fl), "render hovered support link");
        get_pixel(rgba, w, ux, uy, upx);
        check(upx[0] == ((SHIMMY_LINK_HOVER_RGB >> 16) & 0xFF) && upx[2] == (SHIMMY_LINK_HOVER_RGB & 0xFF),
              "a hovered support link darkens");
        check(hash_buffer(rgba, buf_sz) != plain, "hover changes the frame");

        desc.support_url = "https://example.org/a-much-longer-support-page-for-this-port";
        check(shimmy_render_wizard(ctx, &st, NULL, rgba, w, h, &fl), "render support link override");
        for (size_t r = 0; r < fl.region_count; ++r)
            if (fl.regions[r].id == SHIMMY_CTRL_SUPPORT_LINK)
                check(fl.regions[r].rect.w > plain_w, "the override link text is drawn instead");
        desc.support_url = NULL;

        st.install_succeeded = false;
        snprintf(st.error_message, sizeof st.error_message, "Disk full.");
        check(shimmy_render_wizard(ctx, &st, NULL, rgba, w, h, &fl), "render failed Finish");
        for (size_t r = 0; r < fl.region_count; ++r)
            check(fl.regions[r].id != SHIMMY_CTRL_SUPPORT_LINK, "a failed Finish has no support link");
        st.install_succeeded = true;
        st.error_message[0] = '\0';

        st.step = SHIMMY_STEP_READY;
        check(shimmy_render_wizard(ctx, &st, NULL, rgba, w, h, &fl), "render Ready");
        for (size_t r = 0; r < fl.region_count; ++r)
            check(fl.regions[r].id != SHIMMY_CTRL_SUPPORT_LINK, "Ready has no support link");
    }

    /* Header icon: no icon draws the accent square, installer_icon_png draws the real icon, and the
     * sidebar footer carries no library name. */
    {
        st.step = SHIMMY_STEP_SELECT_MEDIA;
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
    st.step = SHIMMY_STEP_DESTINATION;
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

    shimmy_wizard_destroy(&st);
    shimmy_render_destroy(ctx);
    free(rgba);
    puts("shimmy_render tests passed.");
    return 0;
}
