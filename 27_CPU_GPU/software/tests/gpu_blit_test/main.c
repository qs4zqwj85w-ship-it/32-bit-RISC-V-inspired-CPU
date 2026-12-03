/* ===========================================================================
 *  gpu_blit_test -- sprite / bitmap stress
 * ---------------------------------------------------------------------------
 *  OP_BLIT arguments (gpu.h, gpu.sv:706-714):
 *      head   : flags in [19:16]
 *               bit0 transparent (colour key = head[15:0], which gpu_blit
 *                    always sends as 0x0000, so the key is black)
 *               bit1 horizontal flip
 *               bit2 vertical flip
 *               bit3 4bpp source -- NOT SUPPORTED here and never used:
 *                    fb_line only ever interprets the framebuffer as RGB565
 *                    (no bitmap_fmt input is wired in cpu_gpu_top.sv), so an
 *                    8bpp blit would write data the display misinterprets.
 *      arg0   : source SDRAM word address
 *      arg1   : {h, w} in pixels
 *      arg2   : {dy, dx} signed
 *      arg3   : stride in 32-bit words (one row of the SOURCE)
 *
 *  Source layout: two RGB565 pixels per word, low half = even x, exactly as
 *  fb_line reads it (fb_line.sv:76-83).  So a sprite of width w occupies
 *  w/2 words per row.
 *
 *  Assets are uploaded once into SDRAM at word address 0x30000 (the same
 *  region gpu_demo uses): above both framebuffers (FB0 = words 0..0xEFFF,
 *  FB1 = 0x10000..0x1EFFF) and far below the CPU stack at 0x7FFFF0.
 *
 *  Scaling: OP_STRETCH (0x0E) exists and is compiled in (FULL2D is true for
 *  GPU3D == 0), but its st_xstep/st_ystep arguments are 32-bit DDA
 *  accumulators (gpu.sv:914-954) with no documented fixed-point scale, and
 *  nothing in this repository or in gpu_demo has ever exercised it.  It is
 *  therefore NOT used here.
 * ==========================================================================*/
#include "testlib.h"

#define W GPU_SCREEN_W
#define H GPU_SCREEN_H
#define HOLD 120

/* SDRAM word addresses of the uploaded assets. */
#define ASSET_BASE 0x00030000u
#define A_CHEQ     (ASSET_BASE + 0x0000u)   /* 16x16, 128 words, stride 8  */
#define A_ASYM     (ASSET_BASE + 0x0080u)   /* 16x16, 128 words, stride 8  */
#define A_TRANS    (ASSET_BASE + 0x0100u)   /* 16x16, 128 words, stride 8  */
#define A_DIAG     (ASSET_BASE + 0x0180u)   /* 32x32, 512 words, stride 16 */
#define A_S8       (ASSET_BASE + 0x0380u)   /*  8x8 ,  32 words, stride 4  */
#define A_TALL     (ASSET_BASE + 0x03A0u)   /* 16x32, 256 words, stride 8  */
#define A_WIDE     (ASSET_BASE + 0x04A0u)   /* 32x16, 256 words, stride 16 */

static uint32_t sbuf[512];                  /* scratch, uploaded then reused */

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

/* ---- asset builders ------------------------------------------------------
 * Sequential sbuf indexing only: the image is row-major with stride w/2, so
 * no runtime multiply or divide is needed (this build has no M extension). */

static void mk_checker(int w, int h, int shift, uint16_t c0, uint16_t c1)
{
    int idx = 0;
    int x, y;

    for (y = 0; y < h; y++)
        for (x = 0; x < w; x += 2) {
            uint16_t p0 = (((x >> shift) ^ (y >> shift)) & 1) ? c1 : c0;
            uint16_t p1 = ((((x + 1) >> shift) ^ (y >> shift)) & 1) ? c1 : c0;

            sbuf[idx++] = ((uint32_t)p1 << 16) | p0;
        }
}

/* Diagonal stripes plus a 4x4 red block in one corner: horizontal and
 * vertical flips are both unmistakable. */
static void mk_asym(int w, int h)
{
    int idx = 0;
    int x, y;

    for (y = 0; y < h; y++)
        for (x = 0; x < w; x += 2) {
            uint16_t p0 = (((x + y) >> 2) & 1) ? 0xFFE0u : 0x001Fu;
            uint16_t p1 = (((x + 1 + y) >> 2) & 1) ? 0xFFE0u : 0x001Fu;

            sbuf[idx++] = ((uint32_t)p1 << 16) | p0;
        }
    /* 4x4 red block at the top-left corner (words 0 and 1 of rows 0 and 1) */
    sbuf[0] = 0xF800F800u;
    sbuf[1] = 0xF800F800u;
    sbuf[(w >> 1)]     = 0xF800F800u;
    sbuf[(w >> 1) + 1] = 0xF800F800u;
}

/* Black background with a white ring: blitted with flags = 1 the black must
 * be dropped and the background show through. */
static void mk_trans(int w, int h)
{
    int idx = 0;
    int x, y;

    for (y = 0; y < h; y++)
        for (x = 0; x < w; x += 2) {
            uint16_t p0 = (((x >> 1) ^ (y >> 1)) & 4) ? 0xFFFFu : 0x0000u;
            uint16_t p1 = ((((x + 1) >> 1) ^ (y >> 1)) & 4) ? 0xFFFFu : 0x0000u;

            sbuf[idx++] = ((uint32_t)p1 << 16) | p0;
        }
}

static void mk_solid(int w, int h, uint16_t c)
{
    int idx = 0;
    int n = w * h;

    while (idx < n)
        sbuf[idx++] = ((uint32_t)c << 16) | c;
}

static void assets_upload(void)
{
    mk_checker(16, 16, 2, 0xFFFFu, 0x0000u);
    gpu_upload(A_CHEQ, sbuf, 128);

    mk_asym(16, 16);
    gpu_upload(A_ASYM, sbuf, 128);

    mk_trans(16, 16);
    gpu_upload(A_TRANS, sbuf, 128);

    mk_asym(32, 32);
    gpu_upload(A_DIAG, sbuf, 512);

    mk_checker(8, 8, 1, 0xF800u, 0x07E0u);
    gpu_upload(A_S8, sbuf, 32);

    mk_checker(16, 32, 2, 0x07FFu, 0x001Fu);
    gpu_upload(A_TALL, sbuf, 256);

    mk_checker(32, 16, 2, 0xFFE0u, 0x0000u);
    gpu_upload(A_WIDE, sbuf, 256);

    gpu_wait_idle();
}

/* ---- stages -------------------------------------------------------------- */

/* Eight copies of the same sprite: source address and stride. */
static void st_grid(void)
{
    int i;

    gpu_clear(0x0841u);
    for (i = 0; i < 8; i++) {
        int x = 20 + (i & 3) * 72;
        int y = 40 + (i >> 2) * 80;

        gpu_blit(A_CHEQ, 16, 16, x, y, 8, 0);
    }
    hold(HOLD);
}

/* One-pixel-per-frame motion: checks that consecutive blits land on exactly
 * adjacent pixel columns, which is where a word-alignment error shows. */
static void st_step(void)
{
    int f;

    for (f = 0; f < 120; f++) {
        gpu_clear(0x0841u);
        gpu_blit(A_CHEQ, 16, 16, f, 40, 8, 0);
        gpu_blit(A_CHEQ, 16, 16, f, 120, 8, 0);
        gpu_blit(A_CHEQ, 16, 16, f, 200, 8, 0);
        show();
    }
}

/* Orientation: normal, horizontal flip, vertical flip, both.  The red corner
 * block sits at the sprite's top-left, so its position identifies the mode. */
static void st_orient(void)
{
    gpu_clear(0x0841u);
    gpu_fill_rect(30,  30, 16, 16, 0x0000u);
    gpu_fill_rect(110, 30, 16, 16, 0x0000u);
    gpu_fill_rect(190, 30, 16, 16, 0x0000u);
    gpu_fill_rect(270, 30, 16, 16, 0x0000u);

    gpu_blit(A_ASYM, 16, 16, 30,  30, 8, 0);   /* normal        */
    gpu_blit(A_ASYM, 16, 16, 110, 30, 8, 2);   /* bit1 h-flip   */
    gpu_blit(A_ASYM, 16, 16, 190, 30, 8, 4);   /* bit2 v-flip   */
    gpu_blit(A_ASYM, 16, 16, 270, 30, 8, 6);   /* both          */

    gpu_blit(A_DIAG, 32, 32, 30,  120, 16, 0);
    gpu_blit(A_DIAG, 32, 32, 150, 120, 16, 6);
    hold(HOLD);
}

/* Transparency: a black-keyed sprite over a striped background. */
static void st_trans(void)
{
    int i;

    gpu_clear(0x001Fu);
    for (i = 0; i < 20; i++)
        gpu_fill_rect(0, i * 12, W, 6, 0xF800u);

    gpu_blit(A_TRANS, 16, 16, 40, 40, 8, 1);
    gpu_blit(A_TRANS, 16, 16, 140, 100, 8, 1);
    gpu_blit(A_TRANS, 16, 16, 250, 180, 8, 1);

    /* the same sprite without the transparent flag, for comparison: the
     * black background must now hide the stripes */
    gpu_blit(A_TRANS, 16, 16, 40, 160, 8, 0);
    hold(HOLD);
}

/* Thirty sprites in one frame: sustained blit throughput. */
static void st_many(void)
{
    int x, y;

    gpu_clear(0x0841u);
    for (y = 0; y < 3; y++)
        for (x = 0; x < 10; x++)
            gpu_blit(A_CHEQ, 16, 16, 8 + x * 31, 40 + y * 70, 8, 0);
    hold(HOLD);
}

/* Overlapping sprites at small offsets: ordering and clipping. */
static void st_overlap(void)
{
    int i;

    gpu_clear(0x0841u);
    for (i = 0; i < 8; i++)
        gpu_blit(A_S8, 8, 8, 60 + i * 6, 80 + i * 5, 4, 0);

    for (i = 0; i < 6; i++)
        gpu_blit(A_CHEQ, 16, 16, 180 + i * 3, 60 + i * 4, 8, 0);
    hold(HOLD);
}

/* Exact edges and partial clipping at the right/bottom boundary. */
static void st_bounds(void)
{
    gpu_clear(0x0841u);

    gpu_blit(A_CHEQ, 16, 16, 0, 0, 8, 0);                 /* exact TL */
    gpu_blit(A_CHEQ, 16, 16, W - 16, 0, 8, 0);            /* exact TR */
    gpu_blit(A_CHEQ, 16, 16, 0, H - 16, 8, 0);            /* exact BL */
    gpu_blit(A_CHEQ, 16, 16, W - 16, H - 16, 8, 0);       /* exact BR */

    gpu_blit(A_CHEQ, 16, 16, W - 8, 60, 8, 0);            /* half off right */
    gpu_blit(A_CHEQ, 16, 16, 60, H - 8, 8, 0);            /* half off bottom */
    gpu_blit(A_CHEQ, 16, 16, W - 8, H - 8, 8, 0);         /* one quarter */

    gpu_blit(A_S8, 8, 8, W - 4, 120, 4, 0);
    hold(HOLD);
}

/* Stride handling: A_WIDE is 32 px wide (16 words per source row).  Blitting
 * only 16 px wide with stride 16 must take the LEFT half of each row; the
 * fuller blit takes the whole row. */
static void st_stride(void)
{
    int i;

    gpu_clear(0x0841u);

    for (i = 0; i < 4; i++)
        gpu_blit(A_WIDE, 16, 16, 20, 20 + i * 40, 16, 0);   /* left half  */

    gpu_blit(A_WIDE, 32, 16, 120, 20, 16, 0);               /* full row   */
    gpu_blit(A_WIDE, 32, 16, 120, 60, 16, 0);

    /* wrong-stride probe: stride 8 on a 32-px source reads the left half and
     * then the right half of the SAME row, so it must look wrong on purpose */
    gpu_blit(A_WIDE, 32, 16, 200, 140, 8, 0);
    hold(HOLD);
}

/* Four different sprite sizes, including a non-square one. */
static void st_sizes(void)
{
    gpu_clear(0x0841u);

    gpu_blit(A_S8,    8,  8,  20,  40,  4, 0);
    gpu_blit(A_CHEQ, 16, 16,  60,  40,  8, 0);
    gpu_blit(A_TALL, 16, 32, 110,  40,  8, 0);
    gpu_blit(A_DIAG, 32, 32, 160,  40, 16, 0);

    gpu_blit(A_TALL, 16, 32, 20, 140, 8, 0);
    gpu_blit(A_DIAG, 32, 32, 60, 120, 16, 6);
    hold(HOLD);
}

/* Continuous motion of several sprites. */
static void st_move(void)
{
    int f;
    int x0 = 0, y0 = 40, x1 = 200, y1 = 60;

    for (f = 0; f < 180; f++) {
        gpu_clear(0x0841u);

        x0 = f;
        y0 = 40 + ((f & 127) < 64 ? (f & 63) : 127 - (f & 63));
        x1 = 300 - f;
        y1 = 200 - ((f & 127) < 64 ? (f & 63) : 127 - (f & 63));

        gpu_blit(A_CHEQ, 16, 16, x0, y0, 8, 0);
        gpu_blit(A_ASYM, 16, 16, x1, y1, 8, 0);
        gpu_blit(A_S8,    8,  8, x0, y1, 4, 0);
        gpu_blit(A_DIAG, 32, 32, x1, y0, 16, 0);
        show();
    }
}

/* -------------------------------------------------------------------------- */
static void (*const bodies[])(void) = {
    st_grid, st_step, st_orient, st_trans, st_many,
    st_overlap, st_bounds, st_stride, st_sizes, st_move
};

static const char *const names[] = {
    "8 copies of a 16x16 checker sprite",
    "sprite stepping 1 px per frame (word alignment)",
    "orientation: normal / h-flip / v-flip / both",
    "transparency (black key) over striped background",
    "30 sprites in one frame",
    "overlapping sprites at small offsets",
    "exact edges and half-clipped sprites",
    "stride: 16-px window into a 32-px source row",
    "four sprite sizes incl. 16x32",
    "four sprites in continuous motion",
};

#define N_STAGES ((int)(sizeof bodies / sizeof bodies[0]))

int main(void)
{
    int i;

    tl_init();
    tl_banner("gpu_blit_test");
    tl_puts("  sprite / bitmap stress: OP_BLIT with flip and colour key\n");
    tl_puts("  10 stages, looping.  Bottom-left strip = stage index.\n");

    assets_upload();
    tl_puts("  assets uploaded to SDRAM word 0x30000\n");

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
