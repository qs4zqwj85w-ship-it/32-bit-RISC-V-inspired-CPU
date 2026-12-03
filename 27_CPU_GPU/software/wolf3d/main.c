/* ===========================================================================
 *  main.c -- wolf3d: software raycaster on the integrated CPU + 2D Tiny GPU
 * ---------------------------------------------------------------------------
 *  raycast.c turns one camera pose into RC_COLS screen columns (top, bottom,
 *  tile, side).  This file is the only part that knows about hardware: it
 *  issues GPU FILL_RECT commands for those columns and reads keys from the
 *  GPU window's UART receive FIFO.
 *
 *  RENDERING, ONE FRAME
 *    CLEAR floor colour
 *    for each of the 160 columns: FILL_RECT 2 x top (ceiling)
 *                                 FILL_RECT 2 x (bot-top+1) (wall)
 *  WAIT_VBLANK, SWAP, wait idle
 *  That is at most 323 commands / 963 FIFO words: one clear, up to 320
 *  rectangles, one WAIT_VBLANK, and one SWAP.  The FIFO is only 512 words, so
 *  the CPU stalls on GPU_CMD while the GPU drains it -- the back-pressure
 *  documented in cpu_gpu_mmio.sv, never a dropped word.
 *
 *  All four coordinates stay inside 0..319 / 0..239, which is what the 16-bit
 *  coordinate fields of the command words and the 320x240 scanout expect.
 *  The framebuffer is the native 320x240 RGB565 one (fb_line.sv, SRC_W = 320,
 *  256-word row stride), two pixels per ray, never 360x240.
 *
 *  INPUT
 *    Keys arrive over the same UART used to load the image.  cpu_gpu_mmio.sv
 *    exposes them at GPU_RX_STATUS (0x00800104, bit0 = available) and
 *    GPU_RX_DATA (0x00800100, reading pops); program_loader.sv only consumes
 *    bytes while it is receiving an image, so after boot they reach the CPU.
 *    w/s forward-back, a/d turn, q/e strafe, held down as separate presses.
 *    Without any input the view simply stays where it is, so the demo is
 *    fully useful on a board where the receive path is not verified.
 * ==========================================================================*/
#include "gpu.h"
#include "raycast.h"

/* ---- the CPU's own UART window (banner only; see 19_CPU/CPU.sv) --------- */
#define UART_DATA_REG 0x10000000u
#define UART_STAT_REG 0x10000004u

/* ---- scene colours (built once from 8-bit RGB in init_colours) ---------- */
static uint16_t col_ceiling;
static uint16_t col_floor;

/* Base colour of wall tiles 1..8, then 3 distance steps for each of the two
 * face orientations: [tile][side][shade].  Precomputed so the per-column
 * colour costs two shifts and nothing else. */
static uint16_t shade_tab[9][2][3];

static const uint8_t wall_rgb[9][3] = {
    {   0,   0,   0 },     /* 0 unused                                    */
    { 170, 170, 175 },     /* 1 grey stone                                */
    { 190,  60,  50 },     /* 2 red brick                                 */
    {  70, 150,  80 },     /* 3 green block                               */
    { 210, 180, 120 },     /* 4 sand                                      */
    {  70, 110, 190 },     /* 5 blue steel                                */
    { 140,  80, 170 },     /* 6 violet                                    */
    { 140,  40,  40 },     /* 7 dark red                                  */
    { 200, 190,  70 },     /* 8 yellow                                    */
};

static void putc_(char c)
{
    while (REG32(UART_STAT_REG) & 1u)
        ;
    REG8(UART_DATA_REG) = (uint8_t)c;
}

static void puts_(const char *s)
{
    while (*s)
        putc_(*s++);
}

/* --------------------------------------------------------------------------
 *  Colour helpers.  Per-channel shifts only: no multiply, no divide.
 * ------------------------------------------------------------------------*/

/* Take a colour down by 2^step (step 0..2). */
static uint16_t dim565(uint16_t c, int step)
{
    uint32_t r = (c >> 11) & 0x1Fu;
    uint32_t g = (c >> 5) & 0x3Fu;
    uint32_t b = c & 0x1Fu;

    if (step) {
        r >>= step;
        g >>= step;
        b >>= step;
    }
    return (uint16_t)((r << 11) | (g << 5) | b);
}

/* 3/4 of a colour: the classic darker face of a wall cube. */
static uint16_t three_quarters(uint16_t c)
{
    uint32_t r = (c >> 11) & 0x1Fu;
    uint32_t g = (c >> 5) & 0x3Fu;
    uint32_t b = c & 0x1Fu;

    r -= r >> 2;
    g -= g >> 2;
    b -= b >> 2;
    return (uint16_t)((r << 11) | (g << 5) | b);
}

static void init_colours(void)
{
    int t, s, k;

    col_ceiling = gpu_rgb565(32, 36, 48);
    col_floor   = gpu_rgb565(64, 56, 44);

    for (t = 0; t < 9; t++) {
        uint16_t lit = gpu_rgb565(wall_rgb[t][0], wall_rgb[t][1],
                                  wall_rgb[t][2]);

        shade_tab[t][0][0] = lit;                       /* x face, near  */
        shade_tab[t][1][0] = three_quarters(lit);       /* y face, near  */
        for (s = 0; s < 2; s++)
            for (k = 1; k < 3; k++)
                shade_tab[t][s][k] = dim565(shade_tab[t][s][0], k);
    }
}

/* Distance shading: three steps, no division (comparisons only). */
static uint16_t wall_colour(const rc_col_t *c)
{
    unsigned id   = c->tile;
    int      step = (c->dist < (5 * RC_ONE))  ? 0 :
                    (c->dist < (11 * RC_ONE)) ? 1 : 2;

    if (id > 8u)
        id = 8u;
    return shade_tab[id][c->side][step];
}

/* --------------------------------------------------------------------------
 *  Input: drain a bounded number of bytes per frame.
 * ------------------------------------------------------------------------*/
static void poll_keys(rc_camera_t *cam)
{
    int guard = 0;

    while (guard++ < 16 && (REG32(GPU_RX_STATUS) & 1u)) {
        uint8_t k = REG8(GPU_RX_DATA);          /* reading pops the byte */

        switch (k) {
        case 'w': case 'W':
            rc_move(&rc_wolf_world, cam, RC_STEP, 0);
            break;
        case 's': case 'S':
            rc_move(&rc_wolf_world, cam, -RC_STEP, 0);
            break;
        case 'a': case 'A':
            cam->angle = (uint16_t)((cam->angle + RC_ANGLE_UNITS -
                                     RC_TURN_STEP) & (RC_ANGLE_UNITS - 1));
            break;
        case 'd': case 'D':
            cam->angle = (uint16_t)((cam->angle + RC_TURN_STEP) &
                                     (RC_ANGLE_UNITS - 1));
            break;
        case 'q': case 'Q':
            rc_move(&rc_wolf_world, cam, 0, -RC_STEP);
            break;
        case 'e': case 'E':
            rc_move(&rc_wolf_world, cam, 0, RC_STEP);
            break;
        default:
            break;
        }
    }
}

/* --------------------------------------------------------------------------
 *  Draw the column list into the off-screen framebuffer.
 * ------------------------------------------------------------------------*/
static void draw_frame(const rc_col_t *cols)
{
    int i;

    gpu_clear(col_floor);

    for (i = 0; i < RC_COLS; i++) {
        const rc_col_t *c   = &cols[i];
        const int       x   = i * RC_COL_W;
        const int       top = c->top;
        const int       h   = (int)c->bot - top + 1;

        if (c->tile == 0) {
            /* Nothing hit (the demo map is sealed, so this does not happen):
             * leave ceiling/floor rather than drawing a black sliver. */
            gpu_fill_rect(x, 0, RC_COL_W, RC_HORIZON, col_ceiling);
            continue;
        }

        if (top > 0)
            gpu_fill_rect(x, 0, RC_COL_W, top, col_ceiling);
        gpu_fill_rect(x, top, RC_COL_W, h, wall_colour(c));
    }
}

/* --------------------------------------------------------------------------
 *  Entry point
 * ------------------------------------------------------------------------*/
void wolf3d_main(void)
{
    static rc_col_t cols[RC_COLS];
    rc_camera_t     cam;

    /* Wait until SDRAM init and both PLLs are up before touching the GPU. */
    while ((gpu_sys() & (GPU_SYS_INIT | GPU_SYS_PLL)) !=
           (GPU_SYS_INIT | GPU_SYS_PLL))
        ;

    init_colours();
    gpu_reg_write(GPU_REG_LAYER_CTRL, 0x01);    /* bitmap layer on */
    gpu_bg_color(0x0000);
    gpu_wait_idle();

    puts_("\n=== wolf3d ===\n");

    /* Fixed spawn: centre of cell (3,3), facing +x. */
    cam.x     = 3 * RC_ONE + RC_ONE / 2;
    cam.y     = 3 * RC_ONE + RC_ONE / 2;
    cam.angle = 0;

    puts_("keys: w/s move, a/d turn, q/e strafe\n");

    for (;;) {
        poll_keys(&cam);
        rc_cast(&rc_wolf_world, &cam, cols, RC_COLS);
        draw_frame(cols);

        /* Show the finished buffer at the start of a frame, then let the GPU
         * catch up: one frame in flight, so nothing tears and the FIFO never
         * overflows. */
        gpu_wait_vblank();
        gpu_swap();
        gpu_wait_idle();
    }
}

int main(void)
{
    wolf3d_main();
    return 0;
}
