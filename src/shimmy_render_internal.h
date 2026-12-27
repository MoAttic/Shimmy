/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_RENDER_INTERNAL_H
#define SHIMMY_RENDER_INTERNAL_H

/* Color helpers shared by the wizard and the dialog renderer. Colors are 0xRRGGBB. */

#include <stdint.h>

/** Near black or white, whichever reads on rgb. */
uint32_t shimmy_contrast_rgb(uint32_t rgb);

/** Takes delta off every channel, down to 0. */
uint32_t shimmy_darken_rgb(uint32_t rgb, int delta);

#endif
