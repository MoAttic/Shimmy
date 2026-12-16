/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_WIN32_ICON_H
#define SHIMMY_WIN32_ICON_H

/* Paints a decoded brand icon in a Win32 header. Include after windows.h. */

#include <stdint.h>
#include <stdlib.h>

/* Blends size * size RGBA pixels over bg and paints them at x, y. */
static void shimmy_win32_paint_icon(HDC hdc, int x, int y, int size, const uint8_t *rgba, COLORREF bg)
{
    uint8_t *bgra = (uint8_t *)malloc((size_t)size * (size_t)size * 4u);
    if (!bgra)
        return;
    unsigned br = GetRValue(bg), bgc = GetGValue(bg), bb = GetBValue(bg);
    for (int i = 0; i < size * size; ++i) {
        const uint8_t *p = rgba + (size_t)i * 4u;
        unsigned a = p[3];
        bgra[i * 4 + 0] = (uint8_t)((p[2] * a + bb * (255u - a)) / 255u);
        bgra[i * 4 + 1] = (uint8_t)((p[1] * a + bgc * (255u - a)) / 255u);
        bgra[i * 4 + 2] = (uint8_t)((p[0] * a + br * (255u - a)) / 255u);
        bgra[i * 4 + 3] = 255;
    }
    BITMAPINFO bi;
    memset(&bi, 0, sizeof bi);
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = size;
    bi.bmiHeader.biHeight = -size;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    SetDIBitsToDevice(hdc, x, y, (DWORD)size, (DWORD)size, 0, 0, 0, (UINT)size, bgra, &bi, DIB_RGB_COLORS);
    free(bgra);
}

#endif
