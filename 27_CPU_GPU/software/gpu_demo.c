/* ===========================================================================
 *  gpu_demo.c -- smallest end-to-end example of the integrated system
 * ---------------------------------------------------------------------------
 *  Draws into the off-screen framebuffer, then swaps.  Link it at CPU address
 *  0x0008_0000 (SDRAM) with sim/prog/link.ld and boot through a BRAM stub;
 *  see 27_CPU_GPU/sim/ for a working program of that shape.
 *
 *  Fill in your own entry point: this file provides gpu_demo_main(), called
 *  from whatever startup code your build uses.  It needs no libc.
 * ===========================================================================
 */
#include "gpu.h"

/* A 16x16 RGB565 sprite built in RAM, then uploaded to SDRAM once.  Word
 * addresses are SDRAM word addresses, i.e. (cpu_address - 0x1000) / 4. */
#define SPRITE_WORDS  128u            /* 16x16 pixels = 128 words         */
#define SPRITE_ADDR   0x00030000u     /* SDRAM word 0x30000 = byte 0xC0000 */

static uint32_t sprite[SPRITE_WORDS];

static void build_sprite(uint16_t ink, uint16_t paper)
{
    for (int y = 0; y < 16; y++) {
        for (int x = 0; x < 16; x += 2) {
            /* two pixels per 32-bit word: low half = even x */
            uint16_t p0 = ((x + y) & 4) ? ink : paper;
            uint16_t p1 = ((x + 1 + y) & 4) ? ink : paper;
            sprite[(y * 16 + x) >> 1] = ((uint32_t)p1 << 16) | p0;
        }
    }
}

void gpu_demo_main(void)
{
    const uint16_t black  = gpu_rgb565(0, 0, 0);
    const uint16_t blue   = gpu_rgb565(0, 64, 255);
    const uint16_t white  = gpu_rgb565(255, 255, 255);
    const uint16_t yellow = gpu_rgb565(255, 220, 0);

    /* 1. wait until the GPU's SDRAM controller has finished its power-on
     *    initialisation; until then commands would still be accepted but the
     *    memory behind them would not work. */
    while (!(gpu_sys() & GPU_SYS_INIT))
        ;

    gpu_bg_color(black);
    gpu_reg_write(GPU_REG_LAYER_CTRL, 0x01);   /* bitmap layer on */

    /* 2. assets: upload once, then blit many times */
    build_sprite(yellow, 0x0000);
    gpu_upload(SPRITE_ADDR, sprite, SPRITE_WORDS);
    gpu_wait_idle();

    /* 3. first frame into the off-screen buffer (draw_base), then show it */
    gpu_clear(blue);
    gpu_fill_rect(40, 40, 120, 80, white);
    gpu_line(0, 0, GPU_SCREEN_W - 1, GPU_SCREEN_H - 1, yellow);
    gpu_blit(SPRITE_ADDR, 16, 16, 200, 120, 8, 0);
    gpu_wait_idle();
    gpu_swap();

    /* 4. steady state: every frame is drawn off screen and swapped in during
     *    vertical blanking, so no tearing.  The CPU is free between the
     *    command pushes; the GPU keeps drawing while the CPU runs. */
    for (int frame = 0; frame < 60; frame++) {
        int x = 8 + frame * 4;
        int y = 100 + (frame & 7) * 8;

        gpu_wait_vblank();                 /* a queued GPU command, not a CPU loop */
        gpu_clear(blue);
        gpu_fill_rect(0, 220, GPU_SCREEN_W, 8, white);
        gpu_line(0, 239, x, y, yellow);
        gpu_blit(SPRITE_ADDR, 16, 16, x, y, 8, 0);
        gpu_swap();
    }

    gpu_wait_idle();
}
