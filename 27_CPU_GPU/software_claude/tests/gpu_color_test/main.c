/* ===========================================================================
 *  gpu_color_test -- framebuffer, colour-conversion and addressing correctness
 * ---------------------------------------------------------------------------
 *  Every stage is a static pattern held for 120 frames (2 s) so it can be
 *  inspected against the expected picture described in ../../README.md.
 *
 *  What each stage is for:
 *    solid fields      -- pixel data path end to end, all 16 bits of a pixel
 *    colour bars       -- full-width addressing, no dropped words per row
 *    horizontal bars   -- row addressing, no duplicated/missing scanlines
 *    checkerboards     -- no address aliasing between rows or banks
 *    fine stripes      -- word-level alignment inside a 32-bit word (2 px/word)
 *    edges/corners     -- orientation, clipping, off-by-one at the boundary
 *    half split        -- the exact x = 159/160 word/byte seam
 *    dots on a grid    -- single-pixel writes and sub-word write masks
 *
 *  Only CLEAR and FILL_RECT are used, both verified on hardware by gpu_demo.
 * ==========================================================================*/
#include "testlib.h"

#define W GPU_SCREEN_W
#define H GPU_SCREEN_H

#define HOLD   120

/* white, yellow, cyan, green, magenta, red, blue, black */
static const uint16_t pal[8] = {
    0xFFFFu, 0xFFE0u, 0x07FFu, 0x07E0u, 0xF81Fu, 0xF800u, 0x001Fu, 0x0000u
};

static int g_idx, g_total;

static void show(void)
{
    tl_strip(g_idx, g_total);
    gpu_swap();
    tl_hold(1);
}

static void hold(int n)
{
    tl_strip(g_idx, g_total);
    gpu_swap();
    tl_hold(n);
}

/* ---- stages -------------------------------------------------------------- */

static void st_red(void)   { gpu_clear(0xF800u); hold(HOLD); }
static void st_green(void) { gpu_clear(0x07E0u); hold(HOLD); }
static void st_blue(void)  { gpu_clear(0x001Fu); hold(HOLD); }
static void st_white(void) { gpu_clear(0xFFFFu); hold(HOLD); }
static void st_black(void) { gpu_clear(0x0000u); hold(HOLD); }

/* Mid grey: catches a swapped high/low byte, a dropped low nibble, and a
 * channel permutation (0x8410 is R=8 G=32 B=8 if the mapping is right). */
static void st_grey(void)  { gpu_clear(0x8410u); hold(HOLD); }

/* Eight vertical bars, 40 px each: full-width addressing. */
static void st_vbars(void)
{
    int i;

    for (i = 0; i < 8; i++)
        gpu_fill_rect(i * 40, 0, 40, H, pal[i]);
    hold(HOLD);
}

/* Eight horizontal bars, 30 px each: row addressing. */
static void st_hbars(void)
{
    int i;

    for (i = 0; i < 8; i++)
        gpu_fill_rect(0, i * 30, W, 30, pal[i]);
    hold(HOLD);
}

/* 32x32 black/white checkerboard: 10 x 8 blocks. */
static void st_check32(void)
{
    int x, y;

    gpu_clear(0x0000u);
    for (y = 0; y < 8; y++)
        for (x = 0; x < 10; x++)
            if (((x + y) & 1) == 0)
                gpu_fill_rect(x * 32, y * 32, 32, 32, 0xFFFFu);
    hold(HOLD);
}

/* 4-px vertical stripes: one stripe is exactly one 32-bit word, so a word
 * alignment or write-mask fault shows up as stripes of the wrong width. */
static void st_vstripe4(void)
{
    int i;

    gpu_clear(0x0000u);
    for (i = 0; i < 80; i += 2)
        gpu_fill_rect(i * 4, 0, 4, H, 0xFFFFu);
    hold(HOLD);
}

/* 4-px horizontal stripes: 60 bands, tests repeated row bursts. */
static void st_hstripe4(void)
{
    int i;

    gpu_clear(0x0000u);
    for (i = 0; i < 60; i += 2)
        gpu_fill_rect(0, i * 4, W, 4, 0x001Fu);
    hold(HOLD);
}

/* One-pixel border plus four differently coloured 6x6 corner markers:
 * orientation, right/bottom clipping and off-by-one at the edges. */
static void st_edges(void)
{
    gpu_clear(0x0000u);
    gpu_fill_rect(0, 0, W, 1, 0xFFFFu);            /* top    */
    gpu_fill_rect(0, H - 1, W, 1, 0xFFFFu);        /* bottom */
    gpu_fill_rect(0, 0, 1, H, 0xFFFFu);            /* left   */
    gpu_fill_rect(W - 1, 0, 1, H, 0xFFFFu);        /* right  */

    gpu_fill_rect(1, 1, 6, 6, 0xF800u);            /* TL red    */
    gpu_fill_rect(W - 7, 1, 6, 6, 0x07E0u);        /* TR green  */
    gpu_fill_rect(1, H - 7, 6, 6, 0x001Fu);        /* BL blue   */
    gpu_fill_rect(W - 7, H - 7, 6, 6, 0xFFFFu);    /* BR white  */

    hold(HOLD);
}

/* Left half red, right half blue, with a 1-px white seam through the middle.
 * x = 159/160 is the middle of one 32-bit word, so a byte-lane bug breaks
 * exactly this seam. */
static void st_split(void)
{
    gpu_clear(0x0000u);
    gpu_fill_rect(0, 0, 160, H, 0xF800u);
    gpu_fill_rect(160, 0, 160, H, 0x001Fu);
    gpu_fill_rect(160, 0, 1, H, 0xFFFFu);
    gpu_fill_rect(0, H - 2, W, 1, 0xFFFFu);
    hold(HOLD);
}

/* 1x1 rectangles on a 32-px grid (10 x 7): single-pixel writes, which use the
 * narrowest write mask the rect engine can issue. */
static void st_dots(void)
{
    int cx, cy;

    gpu_clear(0x0000u);
    for (cy = 0; cy < 7; cy++)
        for (cx = 0; cx < 10; cx++)
            gpu_fill_rect(cx * 32, cy * 34, 1, 1, 0xFFFFu);
    /* an asymmetric marker so a mirrored or rotated picture is obvious */
    gpu_fill_rect(4, 4, 30, 3, 0xF800u);
    gpu_fill_rect(4, 4, 3, 24, 0xF800u);
    hold(HOLD);
}

/* -------------------------------------------------------------------------- */
static void (*const bodies[])(void) = {
    st_red, st_green, st_blue, st_white, st_black, st_grey,
    st_vbars, st_hbars, st_check32, st_vstripe4, st_hstripe4,
    st_edges, st_split, st_dots
};

static const char *const names[] = {
    "solid red",
    "solid green",
    "solid blue",
    "solid white",
    "solid black",
    "mid grey 0x8410",
    "8 vertical colour bars",
    "8 horizontal colour bars",
    "32x32 black/white checkerboard",
    "4-px vertical white stripes",
    "4-px horizontal blue stripes",
    "1-px border + 4 corner markers (TL red, TR green, BL blue, BR white)",
    "half red / half blue with 1-px white seam at x=160",
    "1-px dots every 32 px + red L marker at top-left",
};

#define N_STAGES ((int)(sizeof bodies / sizeof bodies[0]))

int main(void)
{
    int i;

    tl_init();
    tl_banner("gpu_color_test");
    tl_puts("  framebuffer / colour / addressing correctness\n");
    tl_puts("  14 stages, 2 s each, looping.  Bottom-left strip = stage index.\n");

    g_total = N_STAGES;

    for (;;) {
        for (i = 0; i < N_STAGES; i++) {
            g_idx = i;
            tl_stage(i, N_STAGES, names[i]);
            if (tl_bad())
                tl_abort("error or overflow before stage");
            bodies[i]();
        }
    }
}
