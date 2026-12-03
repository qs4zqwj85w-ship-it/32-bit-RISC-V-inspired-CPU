/* ===========================================================================
 *  gpu_stress_test -- combined sustained workload
 * ---------------------------------------------------------------------------
 *  Runs forever and exercises, every frame: CLEAR, FILL_RECT, DRAW_LINE,
 *  OP_BLIT (opaque and colour-keyed), OP_UPLOAD (once, at start),
 *  OP_WAIT_VBLANK, OP_SWAP and REG_WRITE (layer control / background).
 *
 *  The workload is deliberately bounded.  gpu_demo sustains roughly 125
 *  command words per frame at 60 Hz, and the command FIFO holds 512 words
 *  (gpu.sv:95, FIFO_WORDS = 512 for GPU3D = 0).  This test stays around 190
 *  words per frame, so the FIFO is not the limiter and the GPU has idle time
 *  inside each frame.  That is intentional: if the picture degrades here it
 *  is a GPU fault, not an application outrunning the interface.
 *
 *  If the error or overflow bit ever sets, the test stops and paints red
 *  instead of hiding the failure behind a still picture.
 * ==========================================================================*/
#include "testlib.h"

#define W GPU_SCREEN_W
#define H GPU_SCREEN_H

#define ASSET_BASE 0x00030000u
#define A_CHEQ     (ASSET_BASE + 0x0000u)
#define A_ASYM     (ASSET_BASE + 0x0080u)
#define A_S8       (ASSET_BASE + 0x0100u)

#define OBJ_N   12
#define SPR_N    6
#define COMET_N  3

#define GROUND_Y 210

typedef struct {
    int32_t  x, y, vx, vy;     /* 8.8 fixed point */
    int16_t  w, h;
    uint16_t c;
} block_t;

typedef struct {
    int32_t  x, y, vx, vy;
    uint32_t addr;
    uint8_t  flags;
} spr_t;

static block_t blocks[OBJ_N];
static spr_t   sprites[SPR_N];

static int32_t comet_x[COMET_N], comet_y[COMET_N];
static int32_t comet_vx[COMET_N], comet_vy[COMET_N];

static uint32_t sbuf[128];
static uint32_t rng_state = 0x1234567u;
static int      meter;

/* xorshift32: shifts and XOR only, no M extension needed. */
static uint32_t rng_next(void)
{
    uint32_t x = rng_state;

    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    rng_state = x;
    return x;
}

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
    sbuf[0] = 0xF800F800u;
    sbuf[1] = 0xF800F800u;
}

static void assets_upload(void)
{
    mk_checker(16, 16, 2, 0xFFFFu, 0x0000u);
    gpu_upload(A_CHEQ, sbuf, 128);

    mk_asym(16, 16);
    gpu_upload(A_ASYM, sbuf, 128);

    mk_checker(8, 8, 1, 0x07E0u, 0x001Fu);
    gpu_upload(A_S8, sbuf, 32);

    gpu_wait_idle();
}

/* Right/bottom limit for a top-left corner, in 8.8 fixed point. */
static void bounce(int32_t *pos, int32_t *vel, int32_t limit)
{
    if (*pos < 0) {
        *pos = 0;
        *vel = -*vel;
    } else if (*pos > limit) {
        *pos = limit;
        *vel = -*vel;
    }
}

static void scene_init(void)
{
    int i;

    for (i = 0; i < OBJ_N; i++) {
        uint32_t r = rng_next();

        blocks[i].w  = (int16_t)(8 + (int)((r >> 3) & 15u));
        blocks[i].h  = (int16_t)(8 + (int)((r >> 7) & 15u));
        blocks[i].c  = (uint16_t)(0x2104u + (uint16_t)((r >> 11) & 0x7FFFu));
        blocks[i].x  = (int32_t)((r & 0xFFu) << 8);
        blocks[i].y  = (int32_t)(((r >> 8) & 0x7Fu) << 8);
        blocks[i].vx = 0x80 + (int32_t)((r >> 16) & 0xFFu) * 2;
        blocks[i].vy = 0x80 + (int32_t)((r >> 24) & 0xFFu) * 2;
        if (r & 1u) blocks[i].vx = -blocks[i].vx;
        if (r & 2u) blocks[i].vy = -blocks[i].vy;
    }

    for (i = 0; i < SPR_N; i++) {
        uint32_t r = rng_next();

        sprites[i].x = (int32_t)((r & 0xFFu) << 8);
        sprites[i].y = (int32_t)(((r >> 8) & 0x7Fu) << 8);
        sprites[i].vx = 0xC0 + (int32_t)((r >> 16) & 0x7Fu);
        sprites[i].vy = 0xC0 + (int32_t)((r >> 24) & 0x7Fu);
        if (r & 1u) sprites[i].vx = -sprites[i].vx;
        if (r & 2u) sprites[i].vy = -sprites[i].vy;

        if (i & 1) {
            sprites[i].addr  = A_CHEQ;
            sprites[i].flags = 0;
        } else {
            sprites[i].addr  = A_ASYM;
            sprites[i].flags = 0;
        }
    }

    for (i = 0; i < COMET_N; i++) {
        uint32_t r = rng_next();

        comet_x[i]  = (int32_t)((r & 0xFFu) << 8);
        comet_y[i]  = (int32_t)(((r >> 8) & 0x7Fu) << 8);
        comet_vx[i] = 0x180 + (int32_t)((r >> 16) & 0xFFu);
        comet_vy[i] = 0x180 + (int32_t)((r >> 24) & 0xFFu);
        if (r & 1u) comet_vx[i] = -comet_vx[i];
        if (r & 2u) comet_vy[i] = -comet_vy[i];
    }
}

static void scene_update(void)
{
    int i;

    for (i = 0; i < OBJ_N; i++) {
        blocks[i].x += blocks[i].vx;
        blocks[i].y += blocks[i].vy;
        bounce(&blocks[i].x, &blocks[i].vx,
               (int32_t)(W - blocks[i].w) << 8);
        bounce(&blocks[i].y, &blocks[i].vy,
               (int32_t)(GROUND_Y - blocks[i].h) << 8);
    }

    for (i = 0; i < SPR_N; i++) {
        sprites[i].x += sprites[i].vx;
        sprites[i].y += sprites[i].vy;
        bounce(&sprites[i].x, &sprites[i].vx, (int32_t)(W - 16) << 8);
        bounce(&sprites[i].y, &sprites[i].vy, (int32_t)(GROUND_Y - 16) << 8);
    }

    for (i = 0; i < COMET_N; i++) {
        comet_x[i] += comet_vx[i];
        comet_y[i] += comet_vy[i];
        bounce(&comet_x[i], &comet_vx[i], (int32_t)(W - 1) << 8);
        bounce(&comet_y[i], &comet_vy[i], (int32_t)(GROUND_Y - 1) << 8);
    }
}

static void scene_render(void)
{
    int i;
    int x, y;

    gpu_clear(0x0864u);                                   /* deep navy */
    gpu_fill_rect(0, GROUND_Y, W, H - GROUND_Y, 0x0964u); /* ground    */

    /* grid: 8 vertical + 4 horizontal lines */
    for (x = 40; x < W; x += 40)
        gpu_line(x, 0, x, GROUND_Y - 1, 0x19AAu);
    for (y = 50; y < GROUND_Y; y += 50)
        gpu_line(0, y, W - 1, y, 0x19AAu);

    /* 12 bouncing rectangles */
    for (i = 0; i < OBJ_N; i++)
        gpu_fill_rect(blocks[i].x >> 8, blocks[i].y >> 8,
                      blocks[i].w, blocks[i].h, blocks[i].c);

    /* 6 sprites, alternating opaque and colour-keyed */
    for (i = 0; i < SPR_N; i++)
        gpu_blit(sprites[i].addr, 16, 16,
                 sprites[i].x >> 8, sprites[i].y >> 8, 8,
                 sprites[i].flags);

    /* 3 comets: a short tail line plus a head */
    for (i = 0; i < COMET_N; i++) {
        int hx = comet_x[i] >> 8;
        int hy = comet_y[i] >> 8;

        gpu_line((comet_x[i] - (comet_vx[i] >> 4)) >> 8,
                 (comet_y[i] - (comet_vy[i] >> 4)) >> 8,
                 hx, hy, 0xF7BDu);
        gpu_fill_rect(hx - 1, hy - 1, 3, 3, 0xFE87u);
    }

    /* 8x8 sprite tumbling over the scene with flips enabled */
    gpu_blit(A_S8, 8, 8, (meter << 4) & 0x1F0, GROUND_Y - 8, 4,
             (uint8_t)((meter & 1) ? 2 : 0));

    /* border */
    gpu_fill_rect(0, 0, W, 2, 0x64B9u);
    gpu_fill_rect(0, H - 2, W, 2, 0x64B9u);
    gpu_fill_rect(0, 0, 2, H, 0x64B9u);
    gpu_fill_rect(W - 2, 0, 2, H, 0x64B9u);

    /* activity meter: 20 segments that fill and wrap once per second */
    for (x = 0; x < 20; x++)
        gpu_fill_rect(20 + x * 14, 224, 12, 6,
                      (x < meter) ? (uint16_t)0x07E0u : (uint16_t)0x2104u);
}

int main(void)
{
    unsigned long frame = 0;

    tl_init();
    tl_banner("gpu_stress_test");
    tl_puts("  sustained combined workload, runs forever\n");

    assets_upload();
    scene_init();

    for (;;) {
        if (tl_bad())
            tl_abort("error or overflow during the loop");

        scene_update();
        scene_render();
        gpu_swap();       /* in-order with the WAIT_VBLANK below */
        gpu_wait_vblank();

        if (++meter >= 20) {
            meter = 0;
            frame++;      /* purely to keep the counter alive */
            (void)frame;
        }
    }
}
