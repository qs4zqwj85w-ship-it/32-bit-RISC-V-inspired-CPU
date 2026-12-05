/* ===========================================================================
 *  gpu_swap_test -- double-buffer / SWAP correctness
 * ---------------------------------------------------------------------------
 *  Verified mechanism (do not infer more than this):
 *    - fb_base starts at 0, draw_base at 256 (13-bit, in units of 256 words
 *      == one framebuffer row), so framebuffer 0 is SDRAM words 0..0xEFFF and
 *      framebuffer 1 is words 0x10000..0x1EFFF.
 *    - OP_SWAP exchanges fb_base and draw_base (gpu.sv:668-673) and enters
 *      S_SWAP_WAIT until the display has latched the new base
 *      (base_latched from fb_line), so a swap cannot tear a frame.
 *    - All drawing goes to draw_base, i.e. always to the buffer that is NOT
 *      being displayed.
 *
 *  Stages 3 and 6 are the ones that can actually catch an addressing fault;
 *  the flashing stages are for tearing.
 * ==========================================================================*/
#include "testlib.h"

#define W GPU_SCREEN_W
#define H GPU_SCREEN_H

static int g_idx, g_total;

static void mark(void)
{
    tl_strip(g_idx, g_total);
}

/* Alternate two solid frames slowly: any colour other than pure red/blue, or
 * a horizontal band of the other colour, is tearing. */
static void st_redblue(void)
{
    int k;

    for (k = 0; k < 4; k++) {
        gpu_clear(0xF800u);
        mark();
        gpu_swap();
        tl_hold(30);

        gpu_clear(0x001Fu);
        mark();
        gpu_swap();
        tl_hold(30);
    }
}

/* Maximum contrast, fast swap (every 4 frames).  Tearing shows as grey rows.
 * No stage strip here so the field stays unambiguous. */
static void st_wb(void)
{
    int k;

    for (k = 0; k < 30; k++) {
        gpu_clear(0xFFFFu);
        gpu_swap();
        tl_hold(4);

        gpu_clear(0x0000u);
        gpu_swap();
        tl_hold(4);
    }
}

/* Complementary stripe patterns swapped every 2 frames.  If a swap ever
 * happened mid-frame the stripe phase would break in one horizontal band. */
static void st_stripes(void)
{
    int k, i;

    for (k = 0; k < 30; k++) {
        /* phase A: white bars on black, starting at y = 0 */
        gpu_clear(0x0000u);
        for (i = 0; i < 30; i++)
            gpu_fill_rect(0, i * 8, W, 4, 0xFFFFu);
        gpu_swap();
        tl_hold(2);

        /* phase B: the inverse */
        gpu_clear(0xFFFFu);
        for (i = 0; i < 30; i++)
            gpu_fill_rect(0, i * 8, W, 4, 0x0000u);
        gpu_swap();
        tl_hold(2);
    }
}

/* The off-screen buffer must be invisible until a swap.
 * The marker is drawn into draw_base and then the screen is held for 2 s
 * with no swap at all: the marker must NOT appear.  The swap then makes it
 * appear, which also proves the buffer addresses are distinct. */
static void st_hidden(void)
{
    gpu_clear(0x0000u);
    gpu_fill_rect(100, 80, 120, 80, 0xFFFFu);
    gpu_fill_rect(100, 80, 120, 4, 0xF800u);

    tl_puts("    marker drawn OFF-screen, no swap for 2 s\n");
    tl_hold(120);              /* no gpu_swap(): must stay unchanged */

    tl_puts("    swapping now: a white block must appear\n");
    gpu_swap();
    tl_hold(90);
}

/* Draw into the off-screen buffer one rectangle per frame while the other
 * buffer is on screen, then swap once.  Shows that drawing and display are
 * independent, and that no partial frame is ever shown. */
static void st_slowdraw(void)
{
    int i;

    gpu_clear(0x0000u);
    for (i = 0; i < 30; i++) {
        gpu_fill_rect(4 + i * 10, 60, 8, 120, (i & 1) ? 0xF800u : 0x07E0u);
        tl_hold(1);            /* one frame elapses, still no swap */
    }
    tl_puts("    all 30 bars drawn off-screen; swapping once\n");
    gpu_swap();
    tl_hold(90);
}

/* Swap on every single frame while an object moves: the normal animation
 * case, checked for stutter or a stale frame. */
static void st_everyframe(void)
{
    int f;

    for (f = 0; f < 180; f++) {
        int x = f & 511;

        if (x > 300)
            x = 600 - x;

        gpu_clear(0x0000u);
        gpu_fill_rect(x, 40, 20, 160, 0xFFFFu);
        gpu_fill_rect(x + 4, 60, 12, 120, 0x07E0u);
        gpu_swap();
        tl_hold(1);
    }
}

/* Buffer independence: each frame clears the off-screen buffer and draws
 * exactly ONE corner marker, then swaps.  The expected picture alternates
 * between "red top-left" and "blue bottom-right".  Seeing both markers at
 * once, or a marker that never clears, means fb_base/draw_base are aliased. */
static void st_addrmark(void)
{
    int k;

    for (k = 0; k < 8; k++) {
        gpu_clear(0x0000u);
        if (k & 1)
            gpu_fill_rect(W - 30, H - 30, 26, 26, 0x001Fu);   /* blue, BR */
        else
            gpu_fill_rect(4, 4, 26, 26, 0xF800u);             /* red, TL  */
        gpu_swap();
        tl_hold(20);
    }
}

/* Rapid full-frame update: clear, several primitives, swap, every frame. */
static void st_rapid(void)
{
    int f;

    for (f = 0; f < 200; f++) {
        int x = (f * 3) & 511;

        if (x > 280)
            x = 560 - x;

        gpu_clear(0x0841u);
        gpu_fill_rect(x, 20, 40, 30, 0xF800u);
        gpu_fill_rect(W - 60 - x, 90, 40, 30, 0x07E0u);
        gpu_fill_rect(20, x + 150, 30, 30, 0xFFE0u);
        gpu_line(0, 0, W - 1, H - 1, 0xFFFFu);
        gpu_line(0, H - 1, W - 1, 0, 0xFFFFu);
        gpu_swap();
        tl_hold(1);
    }
}

/* -------------------------------------------------------------------------- */
static void (*const bodies[])(void) = {
    st_redblue, st_wb, st_stripes, st_hidden, st_slowdraw,
    st_everyframe, st_addrmark, st_rapid
};

static const char *const names[] = {
    "red / blue alternating, swap every 30 frames (tearing)",
    "white / black alternating, swap every 4 frames (max contrast)",
    "complementary stripe patterns, swap every 2 frames",
    "off-screen marker held 2 s WITHOUT swap, then swapped in",
    "30 bars drawn off-screen over 30 frames, then one swap",
    "swap every frame while an object moves",
    "one corner marker per buffer, alternating (address independence)",
    "rapid clear+draw+swap every frame, 200 frames",
};

#define N_STAGES ((int)(sizeof bodies / sizeof bodies[0]))

int main(void)
{
    int i;

    tl_init();
    tl_banner("gpu_swap_test");
    tl_puts("  double buffering: OP_SWAP, base latching, tearing\n");
    tl_puts("  8 stages.  Watch for bands of the other frame (tearing).\n");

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
