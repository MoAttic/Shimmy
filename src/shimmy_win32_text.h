/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_WIN32_TEXT_H
#define SHIMMY_WIN32_TEXT_H

/* UTF-8 text for Win32 controls, shared by the wizard and the dialog window. */

#include <windows.h>

#include <stdlib.h>
#include <string.h>

/* Writes src as UTF-16 for display. Text longer than dst is cut and always ends with a zero, which
 * MultiByteToWideChar alone does not promise. */
static inline void shimmy_win32_text(const char *src, wchar_t *dst, int cap)
{
    dst[0] = L'\0';
    if (!src || !src[0])
        return;
    int need = MultiByteToWideChar(CP_UTF8, 0, src, -1, NULL, 0);
    if (need <= cap) {
        if (need <= 0 || MultiByteToWideChar(CP_UTF8, 0, src, -1, dst, cap) <= 0)
            dst[0] = L'\0';
        return;
    }
    wchar_t *whole = (wchar_t *)malloc((size_t)need * sizeof *whole);
    if (!whole)
        return;
    if (MultiByteToWideChar(CP_UTF8, 0, src, -1, whole, need) > 0) {
        int keep = cap - 1;
        if (keep > 0 && whole[keep - 1] >= 0xD800 && whole[keep - 1] <= 0xDBFF)
            --keep; /* Never half of a surrogate pair. */
        memcpy(dst, whole, (size_t)keep * sizeof *dst);
        dst[keep] = L'\0';
    }
    free(whole);
}

#endif
