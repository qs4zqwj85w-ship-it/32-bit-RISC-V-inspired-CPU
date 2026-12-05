/* ===========================================================================
 *  draw_gpu.c -- draw.h on the board: GPU commands through gpu.h
 *  Rectangles are clipped here (the FILL_RECT fields are unsigned); the
 *  TRIANGLE command clips by itself.
 * ==========================================================================*/
#include "draw.h"
#include "gpu.h"

void draw_clear(uint16_t color)
{
    gpu_clear(color);
}

void draw_rect(int x0, int y0, int x1, int y1, uint16_t color)
{
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > GPU_SCREEN_W) x1 = GPU_SCREEN_W;
    if (y1 > GPU_SCREEN_H) y1 = GPU_SCREEN_H;
    if (x1 <= x0 || y1 <= y0)
        return;
    gpu_fill_rect(x0, y0, x1 - x0, y1 - y0, color);
}

void draw_tri(int x0, int y0, int x1, int y1, int x2, int y2, uint16_t color)
{
    gpu_triangle(x0, y0, x1, y1, x2, y2, color);
}
