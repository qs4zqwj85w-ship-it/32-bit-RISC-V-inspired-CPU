/* ===========================================================================
 *  main.c -- ISO SIEGE on the integrated CPU + 2D Tiny GPU (board entry point)
 * ---------------------------------------------------------------------------
 *  Each frame: drain the PC serial queue into input.c, run as many 1/60 s
 *  game ticks as really passed, draw, wait for vertical blank, swap.
 *
 *  Controller: py 27_CPU_GPU/tools/pad_bridge.py --twin
 *  Keyboard (serial terminal): w/a/s/d move, i/j/k/l aim + fire, space fire,
 *  e dash, r restart.
 *  Frame-rate probe: one 'F' on the UART every 16 frames (tools/fps_probe.py).
 * ==========================================================================*/
#include "gpu.h"
#include "game.h"
#include "input.h"
#include "render.h"

#define UART_DATA_REG 0x10000000u
#define UART_STAT_REG 0x10000004u

static game_t     game;
static in_state_t input;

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

int main(void)
{
    uint32_t frame_no = 0;

    while ((gpu_sys() & (GPU_SYS_INIT | GPU_SYS_PLL)) != (GPU_SYS_INIT | GPU_SYS_PLL))
        ;
    gpu_reg_write(GPU_REG_LAYER_CTRL, 0x01);
    gpu_bg_color(0x0000);
    gpu_wait_idle();

    puts_("\n=== iso siege ===\n");
    puts_("controller: py 27_CPU_GPU/tools/pad_bridge.py --twin\n");
    puts_("keyboard: wasd move, ijkl aim+fire, space fire, e dash, r restart\n");

    render_init();
    in_init(&input);
    game_reset(&game);

    for (;;) {
        int guard = 0, ticks, k;
        g_input_t in;

        if ((++frame_no & 15u) == 0)
            putc_('F');

        while (guard++ < 600 && (REG32(GPU_RX_STATUS) & RX_ST_VALID))
            in_byte(&input, REG8(GPU_RX_DATA));

        ticks = in_frame_ticks(&input);
        for (k = 0; k < ticks; k++) {
            in_tick(&input, &in);
            game_tick(&game, &in);
        }

        render_frame(&game);
        gpu_wait_vblank();
        gpu_swap();
        gpu_wait_idle();
    }
}
