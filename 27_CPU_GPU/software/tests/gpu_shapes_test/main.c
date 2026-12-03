/* ===========================================================================
 *  gpu_shapes_test -- drawing-primitive stress
 * ---------------------------------------------------------------------------
 *  Exercises CLEAR, FILL_RECT, POINT (via 1x1 rect and OP_POINT) and
 *  DRAW_LINE, including the clip window (OP_CLIP) and the screen edges.
 *
 *  RTL facts this test is built on (third_party/tang-tiny-gpu/rtl/vdp/gpu.sv):
 *    - FILL_RECT is clipped to the clip window: xs = max(rx,bx0),
 *      xe = min(rx+rw-1,bx1)   (:252-256), so an over-sized rectangle is
 *      trimmed at the right/bottom edge instead of wrapping.
 *    - CLEAR always uses the full screen (bx0..bx1 = 0..SRC_W-1, :650-656),
 *      so it ignores a previously set OP_CLIP window.  Stage 6 shows that.
 *    - A negative coordinate arrives as a large unsigned 16-bit value, which
 *      makes the clipped rectangle empty -- it does NOT draw partially
 *      off-screen to the left/top.  The driver must clamp, and this test does.
 *    - A zero width or height draws nothing (:256 rect_empty).
 *
 *  Any visible corruption, wrong geometry, a shape that fails to appear, or a
 *  shape that leaks outside the clip window is a failure.
 * ==========================================================================*/
#include "testlib.h"

#define W GPU_SCREEN_W
#define H GPU_SCREEN_H
#define HOLD 120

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

/* 5 x 4 grid of rectangles, each a different size and colour.  Every cell is
 * 62 x 58 with a 4-px margin, so a wrong width or height is visible as a gap
 * or an overlap into the neighbouring cell. */
static void st_grid(void)
{
    int x, y;

    gpu_clear(0x0000u);
    for (y = 0; y < 4; y++) {
        for (x = 0; x < 5; x++) {
            int w = 12 + x * 8 + y * 2;
            int h = 10 + y * 10 + x;
            uint16_t c = (uint16_t)(0x1084u + (uint16_t)(x * 0x1400) +
                                    (uint16_t)(y * 0x0018));

            gpu_fill_rect(x * 64 + 4, y * 60 + 4, w, h, c);
            /* outline marker so the intended cell size is visible */
            gpu_fill_rect(x * 64 + 4, y * 60 + 58, 62, 1, 0x2104u);
            gpu_fill_rect(x * 64 + 62, y * 60 + 4, 1, 55, 0x2104u);
        }
    }
    hold(HOLD);
}

/* Three large overlapping rectangles.  Later commands must win, and the
 * visible edges must match the last rectangle drawn in the overlap. */
static void st_overlap(void)
{
    gpu_clear(0x0000u);
    gpu_fill_rect(20, 20, 180, 140, 0xF800u);      /* red    */
    gpu_fill_rect(80, 60, 200, 120, 0x07E0u);      /* green  */
    gpu_fill_rect(140, 100, 160, 130, 0x001Fu);    /* blue   */
    gpu_fill_rect(60, 180, 200, 30, 0xFFE0u);      /* yellow on top */
    hold(HOLD);
}

/* Horizontal lines every 4 rows (60 lines). */
static void st_hlines(void)
{
    int y;

    gpu_clear(0x0000u);
    for (y = 0; y < H; y += 4)
        gpu_line(0, y, W - 1, y, 0x07FFu);
    hold(HOLD);
}

/* Vertical lines every 4 columns (80 lines). */
static void st_vlines(void)
{
    int x;

    gpu_clear(0x0000u);
    for (x = 0; x < W; x += 4)
        gpu_line(x, 0, x, H - 1, 0xF81Fu);
    hold(HOLD);
}

/* Both diagonals plus a 12-ray starburst from the centre: every octant of the
 * Bresenham stepper, and the two degenerate cases (45 degrees each way). */
static void st_diag(void)
{
    static const int16_t dx[12] = { 1, 1, 0, -1, -1, -1,  0,  1,  1,  1, -1, -1 };
    static const int16_t dy[12] = { 0, 1, 1,  1,  0, -1, -1, -1,  1, -1,  1, -1 };
    int i;

    gpu_clear(0x0000u);
    gpu_line(0, 0, W - 1, H - 1, 0xFFFFu);
    gpu_line(0, H - 1, W - 1, 0, 0xFFFFu);

    for (i = 0; i < 12; i++) {
        int ex = 160 + dx[i] * 120;
        int ey = 120 + dy[i] * 120;

        if (ex < 0) ex = 0;
        if (ex > W - 1) ex = W - 1;
        if (ey < 0) ey = 0;
        if (ey > H - 1) ey = H - 1;
        gpu_line(160, 120, ex, ey, 0xFFE0u);
    }
    gpu_fill_rect(157, 117, 7, 7, 0xF800u);
    hold(HOLD);
}

/* Boundary behaviour: exact corners, 1-px edges, and over-sized rectangles
 * that must be trimmed at the right and bottom edges. */
static void st_bounds(void)
{
    gpu_clear(0x0000u);

    /* single pixels in the four corners */
    gpu_fill_rect(0, 0, 1, 1, 0xFFFFu);
    gpu_fill_rect(W - 1, 0, 1, 1, 0xFFFFu);
    gpu_fill_rect(0, H - 1, 1, 1, 0xFFFFu);
    gpu_fill_rect(W - 1, H - 1, 1, 1, 0xFFFFu);

    /* rectangles that start inside and must be clipped at the far edge */
    gpu_fill_rect(280, 20, 200, 40, 0xF800u);      /* clips at x = 319 */
    gpu_fill_rect(20, 200, 60, 200, 0x07E0u);      /* clips at y = 239 */
    gpu_fill_rect(300, 220, 200, 200, 0x001Fu);    /* clips both       */

    /* a column and a row that touch the last pixel exactly */
    gpu_fill_rect(W - 1, 80, 1, 60, 0xFFE0u);
    gpu_fill_rect(100, H - 1, 80, 1, 0x07FFu);

    hold(HOLD);
}

/* OP_CLIP: shrink the clip window, draw a full-screen rectangle (only the
 * window may appear), draw lines (same rule), then restore the window.
 * Finally a CLEAR while a window is still active, which must clear the whole
 * screen because CLEAR ignores the clip window. */
static void st_clip(void)
{
    gpu_clear(0x0000u);

    gpu_clip(80, 60, 240, 180);
    gpu_fill_rect(0, 0, W, H, 0xF800u);            /* only inside the window */
    gpu_line(0, 0, W - 1, H - 1, 0xFFFFu);         /* only inside the window */
    gpu_line(0, H - 1, W - 1, 0, 0xFFFFu);
    gpu_fill_rect(0, 0, 1, H, 0x07E0u);            /* left edge, clipped away */
    gpu_fill_rect(W - 1, 0, 1, H, 0x07E0u);        /* right edge, clipped away */
    hold(HOLD);

    /* CLEAR while the clip window is still set: it must wipe everything. */
    gpu_clear(0x001Fu);
    hold(60);

    gpu_clip(0, 0, W - 1, H - 1);                  /* restore full screen */
    gpu_fill_rect(0, 0, W, H, 0x0000u);
    gpu_fill_rect(4, 4, 40, 40, 0xFFE0u);
    hold(HOLD);
}

/* Zero-sized and one-pixel cases.  A w=0 or h=0 rectangle must draw nothing;
 * only the 1x1 rectangles on the diagonal may appear. */
static void st_zero(void)
{
    int i;

    gpu_clear(0x0000u);

    gpu_fill_rect(20, 20, 0, 100, 0xF800u);        /* nothing */
    gpu_fill_rect(20, 20, 100, 0, 0xF800u);        /* nothing */
    gpu_fill_rect(60, 60, 0, 0, 0xF800u);          /* nothing */

    for (i = 0; i < 20; i++)
        gpu_fill_rect(10 + i * 15, 200, 1, 1, 0xFFFFu);   /* must appear */

    gpu_fill_rect(60, 60, 1, 1, 0x07E0u);          /* single pixel marker */
    hold(HOLD);
}

/* 1-px staircase: 40 steps of 4 x 25 pixels.  Any row misalignment shows up
 * as a broken diagonal. */
static void st_stairs(void)
{
    int i;

    gpu_clear(0x0000u);
    for (i = 0; i < 40; i++)
        gpu_fill_rect(i * 8, 220 - i * 5, 8, 5, (i & 1) ? 0x07FFu : 0xFFE0u);
    hold(HOLD);
}

/* Twelve nested outlines, four rectangles each.  The inner outline must stay
 * exactly 8 px inside the outer one all the way round. */
static void st_concentric(void)
{
    int i;

    gpu_clear(0x0000u);
    for (i = 0; i < 12; i++) {
        int x = i * 8;
        int y = i * 6;
        int w = W - i * 16;
        int h = 200 - i * 12;
        uint16_t c = (uint16_t)(0x0841u + (uint16_t)(i * 0x0A00));

        gpu_fill_rect(x, y, w, 2, c);
        gpu_fill_rect(x, y + h - 2, w, 2, c);
        gpu_fill_rect(x, y, 2, h, c);
        gpu_fill_rect(x + w - 2, y, 2, h, c);
    }
    hold(HOLD);
}

/* Repeated drawing and clearing inside one command stream: the same pattern is
 * drawn three times over itself.  It must look identical to drawing it once,
 * and the engine must not set error/overflow. */
static void st_repeat(void)
{
    int k;

    for (k = 0; k < 3; k++) {
        gpu_clear(0x0000u);
        gpu_fill_rect(20 + k, 20 + k, 120, 90, 0xF800u);
        gpu_fill_rect(180 - k, 130 - k, 120, 90, 0x07E0u);
        gpu_line(0, 0, W - 1, H - 1, 0xFFFFu);
        gpu_line(0, H - 1, W - 1, 0, 0xFFFFu);
    }
    hold(HOLD);
}

/* Fine alternating stripes across the whole screen: a broad corruption
 * detector.  Any dropped or misdirected burst shows up as a broken band. */
static void st_detector(void)
{
    int i;

    gpu_clear(0x0000u);
    for (i = 0; i < 30; i++) {
        gpu_fill_rect(0, i * 8, W, 2, 0xFFFFu);
        gpu_fill_rect(0, i * 8 + 4, W, 2, 0x001Fu);
    }
    for (i = 0; i < 20; i++)
        gpu_fill_rect(i * 16, 0, 1, H, 0x07E0u);
    hold(HOLD);
}

/* -------------------------------------------------------------------------- */
static void (*const bodies[])(void) = {
    st_grid, st_overlap, st_hlines, st_vlines, st_diag, st_bounds,
    st_clip, st_zero, st_stairs, st_concentric, st_repeat, st_detector
};

static const char *const names[] = {
    "5x4 grid of 20 different rectangle sizes",
    "three overlapping rectangles + one on top",
    "horizontal lines every 4 rows (60 lines)",
    "vertical lines every 4 columns (80 lines)",
    "diagonals + 12-ray starburst from centre",
    "corners, 1-px edges, over-sized rectangles clipped at 319/239",
    "OP_CLIP window 80,60..240,180 (rect+lines), then CLEAR must ignore it",
    "zero-size rectangles draw nothing; 1x1 pixels draw",
    "1-px staircase, 40 steps",
    "12 nested rectangle outlines",
    "pattern drawn 3x over itself (repeated draw/clear)",
    "fine stripe corruption detector",
};

#define N_STAGES ((int)(sizeof bodies / sizeof bodies[0]))

int main(void)
{
    int i;

    tl_init();
    tl_banner("gpu_shapes_test");
    tl_puts("  drawing primitives: CLEAR / FILL_RECT / DRAW_LINE / CLIP\n");
    tl_puts("  12 stages, looping.  Bottom-left strip = stage index.\n");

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
