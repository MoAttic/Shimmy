/* SPDX-License-Identifier: MIT */
#include "shimmy/shimmy.h"
#include "shimmy/desktop.h"
#include "shimmy/render.h"
#include "shimmy/wizard.h"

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

    ShimmyRenderContext *ctx = shimmy_render_create();
    check(ctx != NULL, "create render context");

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
            bool found_desk = false;
            for (size_t r = 0; r < layout.region_count; ++r) {
                if (layout.regions[r].id == SHIMMY_CTRL_TOGGLE_DESKTOP)
                    found_desk = true;
            }
            check(found_desk, "Destination exposes Desktop shortcut checkbox");
        }
    }

    for (int i = 0; i < (int)SHIMMY_STEP_COUNT; ++i) {
        for (int j = i + 1; j < (int)SHIMMY_STEP_COUNT; ++j) {
            check(step_hashes[i] != step_hashes[j], "every wizard step renders a distinct framebuffer");
        }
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
