/* SPDX-License-Identifier: MIT */
/* PNG decode, area scaling and brand icon choice for the installer, uninstaller and dialog headers. */
#include "shimmy/render.h"
#include "shimmy/shimmy.h"
#include "test_shimmy_png_fixtures.h"
#include "must_format.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

static int px_is(const uint8_t *rgba, int w, int x, int y, int r, int g, int b, int a)
{
    const uint8_t *p = rgba + ((size_t)y * (size_t)w + (size_t)x) * 4u;
    return p[0] == r && p[1] == g && p[2] == b && p[3] == a;
}

/* The gradient fixture: x*16, y*16, (x+y)*8, 255-x*8 at every pixel. */
static void check_gradient(const uint8_t *png, size_t size, const char *what)
{
    uint8_t *rgba = NULL;
    int w = 0, h = 0;
    char msg[160];
    must_format(msg, sizeof msg, "%s decodes", what);
    check(shimmy_png_decode(png, size, &rgba, &w, &h) && w == 16 && h == 16, msg);
    if (!rgba) {
        return;
    }
    int bad = 0;
    for (int y = 0; y < 16; ++y) {
        for (int x = 0; x < 16; ++x) {
            if (!px_is(rgba, w, x, y, (x * 16) % 256, (y * 16) % 256, ((x + y) * 8) % 256, (255 - x * 8) % 256)) {
                bad++;
            }
        }
    }
    must_format(msg, sizeof msg, "%s matches every pixel through all five row filters", what);
    check(bad == 0, msg);
    free(rgba);
}

static void test_decode(void)
{
    check_gradient(k_png_rgba_dynamic, sizeof k_png_rgba_dynamic, "dynamic Huffman RGBA");
    check_gradient(k_png_rgba_fixed, sizeof k_png_rgba_fixed, "fixed Huffman RGBA");
    check_gradient(k_png_rgba_stored, sizeof k_png_rgba_stored, "stored RGBA");

    uint8_t *rgba = NULL;
    int w = 0, h = 0;
    check(shimmy_png_decode(k_png_palette4, sizeof k_png_palette4, &rgba, &w, &h) && w == 5 && h == 2,
          "4 bit palette decodes");
    if (rgba) {
        check(px_is(rgba, w, 0, 0, 255, 0, 0, 255) && px_is(rgba, w, 1, 0, 0, 255, 0, 128) &&
                  px_is(rgba, w, 2, 0, 0, 0, 255, 0) && px_is(rgba, w, 0, 1, 0, 255, 0, 128) &&
                  px_is(rgba, w, 3, 0, 255, 0, 0, 255) && px_is(rgba, w, 4, 1, 0, 0, 255, 0),
              "palette indexes and tRNS alpha land on the right pixels");
        free(rgba);
    }
    rgba = NULL;
    check(shimmy_png_decode(k_png_gray16, sizeof k_png_gray16, &rgba, &w, &h) && w == 3 && h == 1,
          "16 bit gray decodes");
    if (rgba) {
        check(px_is(rgba, w, 0, 0, 0, 0, 0, 255) && px_is(rgba, w, 1, 0, 128, 128, 128, 255) &&
                  px_is(rgba, w, 2, 0, 255, 255, 255, 255),
              "16 bit gray keeps the high byte");
        free(rgba);
    }

    rgba = (uint8_t *)1;
    check(!shimmy_png_decode(k_png_rgba_interlaced, sizeof k_png_rgba_interlaced, &rgba, &w, &h) && rgba == NULL,
          "an interlaced PNG is refused and leaves no buffer");
    check(!shimmy_png_decode(k_png_rgba_dynamic, 40, &rgba, &w, &h), "a truncated PNG is refused");
    uint8_t broken[sizeof k_png_rgba_dynamic];
    memcpy(broken, k_png_rgba_dynamic, sizeof broken);
    broken[1] = 'X';
    check(!shimmy_png_decode(broken, sizeof broken, &rgba, &w, &h), "a bad signature is refused");
    memcpy(broken, k_png_rgba_dynamic, sizeof broken);
    for (size_t i = 60; i < 120; ++i) {
        broken[i] ^= 0x5A;
    }
    check(!shimmy_png_decode(broken, sizeof broken, &rgba, &w, &h), "damaged deflate data is refused");
    check(!shimmy_png_decode(NULL, 0, &rgba, &w, &h), "no data is refused");
}

static void test_scale(void)
{
    /* One opaque red pixel and three transparent blue ones: the blue never bleeds into the edge. */
    const uint8_t src[16] = {255, 0, 0, 255, 0, 0, 255, 0, 0, 0, 255, 0, 0, 0, 255, 0};
    uint8_t one[4];
    shimmy_rgba_scale(src, 2, 2, one, 1, 1);
    check(one[0] == 255 && one[1] == 0 && one[2] == 0 && one[3] == 63, "area scaling averages premultiplied");

    uint8_t big[4 * 4 * 4];
    shimmy_rgba_scale(src, 2, 2, big, 4, 4);
    check(big[0] == 255 && big[3] == 255 && big[(3 * 4 + 3) * 4 + 3] == 0, "upscaling repeats source pixels");
}

static void test_brand_icon(void)
{
    ShimmyGameDescriptor d;
    memset(&d, 0, sizeof d);
    size_t n = 1;
    check(shimmy_brand_icon_png(&d, false, &n) == NULL && n == 0, "no icon answers NULL");
    check(shimmy_brand_icon_png(NULL, true, &n) == NULL, "NULL descriptor answers NULL");

    d.installer_icon_png = k_png_teal_icon;
    d.installer_icon_png_size = sizeof k_png_teal_icon;
    check(shimmy_brand_icon_png(&d, false, &n) == k_png_teal_icon && n == sizeof k_png_teal_icon,
          "the installer header picks installer_icon_png");
    check(shimmy_brand_icon_png(&d, true, &n) == k_png_teal_icon, "the game header falls back to installer_icon_png");

    d.game_icon_png = k_png_rgba_dynamic;
    d.game_icon_png_size = sizeof k_png_rgba_dynamic;
    check(shimmy_brand_icon_png(&d, true, &n) == k_png_rgba_dynamic, "the game header picks game_icon_png first");
    check(shimmy_brand_icon_png(&d, false, &n) == k_png_teal_icon, "the installer header keeps installer_icon_png");

    uint8_t icon[48 * 48 * 4];
    check(shimmy_brand_icon_rgba(&d, false, 48, icon) && px_is(icon, 48, 24, 24, 0x14, 0xB8, 0xA6, 0xFF),
          "the installer icon scales to 48 px with its own color");

    ShimmyGameDescriptor bad;
    memset(&bad, 0, sizeof bad);
    static const uint8_t junk[16] = {0x89, 'P', 'N', 'G', 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
    bad.installer_icon_png = junk;
    bad.installer_icon_png_size = sizeof junk;
    check(!shimmy_brand_icon_rgba(&bad, false, 48, icon), "an icon that does not decode answers false");
}

/* The embedded Ko-fi badge: a real PNG in the library, decoded by the same reader, at its size. */
static void test_support_badge(void)
{
    size_t size = 0;
    const uint8_t *png = shimmy_support_badge_png(&size);
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    check(png != NULL && size > 1000 && memcmp(png, sig, 8) == 0, "the badge is an embedded PNG");
    check(shimmy_support_badge_png(NULL) == png, "the size out pointer is optional");
    uint8_t *full = NULL;
    int w = 0, h = 0;
    check(shimmy_png_decode(png, size, &full, &w, &h), "the badge PNG decodes");
    check(w == SHIMMY_SUPPORT_BADGE_W && h == SHIMMY_SUPPORT_BADGE_H, "the badge is 197 by 28, the SVG size");
    free(full);

    static uint8_t plain[SHIMMY_SUPPORT_BADGE_W * SHIMMY_SUPPORT_BADGE_H * 4];
    static uint8_t hover[SHIMMY_SUPPORT_BADGE_W * SHIMMY_SUPPORT_BADGE_H * 4];
    check(shimmy_support_badge_rgba(false, plain), "the badge decodes to RGBA");
    check(shimmy_support_badge_rgba(true, hover), "the hovered badge decodes to RGBA");
    check(!shimmy_support_badge_rgba(false, NULL), "a NULL buffer is refused");
    int field = 0, white = 0, opaque = 0;
    for (int i = 0; i < SHIMMY_SUPPORT_BADGE_W * SHIMMY_SUPPORT_BADGE_H; ++i) {
        const uint8_t *p = plain + (size_t)i * 4u;
        field += p[0] == 0xF5 && p[1] == 0x78 && p[2] == 0x73;
        white += p[0] == 0xFF && p[1] == 0xFF && p[2] == 0xFF;
        opaque += p[3] == 0xFF;
    }
    check(opaque == SHIMMY_SUPPORT_BADGE_W * SHIMMY_SUPPORT_BADGE_H, "the badge is opaque to its edges");
    check(field > SHIMMY_SUPPORT_BADGE_W * SHIMMY_SUPPORT_BADGE_H / 2, "most of the badge is the f57873 field");
    check(white > 200, "the badge carries white lettering and the cup logo");
    check(plain[0] == 0xF5 && plain[1] == 0x78 && plain[2] == 0x73, "the top left corner is the field");
    const uint8_t *last = plain + ((size_t)SHIMMY_SUPPORT_BADGE_W * SHIMMY_SUPPORT_BADGE_H - 1) * 4u;
    check(last[0] == 0xF5 && last[1] == 0x78 && last[2] == 0x73, "the bottom right corner is the field");
    check(hover[0] == 0xF5 * 7 / 8 && hover[1] == 0x78 * 7 / 8 && hover[2] == 0x73 * 7 / 8 && hover[3] == 0xFF,
          "hover darkens the badge by an eighth");
    check(strcmp(SHIMMY_SUPPORT_BADGE_LABEL, "Support me on Ko-fi") == 0, "the badge's accessible name is its text");
}

int main(void)
{
    test_decode();
    test_scale();
    test_brand_icon();
    test_support_badge();
    printf("test_shimmy_png: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
