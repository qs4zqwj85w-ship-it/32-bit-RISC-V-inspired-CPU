/* ===========================================================================
 *  draw.h -- the only drawing calls render.c makes
 * ---------------------------------------------------------------------------
 *  draw_gpu.c implements them with GPU commands for the board; host/ has a
 *  software version that writes screenshots.  Every call is clipped to the
 *  320x240 screen by the implementation, so callers may pass any rectangle.
 * ==========================================================================*/
#ifndef DRAW_H
#define DRAW_H

#include <stdint.h>

/* RGB565 from 8-bit channels, usable in constant initialisers. */
#define RGB(r, g, b) ((uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)))

void draw_clear(uint16_t color);
/* Half-open rectangle: pixels x0 <= x < x1, y0 <= y < y1. */
void draw_rect(int x0, int y0, int x1, int y1, uint16_t color);
/* Filled triangle, either winding (same rule as the GPU's TRIANGLE command). */
void draw_tri(int x0, int y0, int x1, int y1, int x2, int y2, uint16_t color);

#endif /* DRAW_H */
