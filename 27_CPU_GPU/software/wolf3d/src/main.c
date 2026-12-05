#include <stdint.h>
#include "gpu.h"

#define FB0 ((volatile uint16_t *)(uintptr_t)FB0_BASE)
#define FB1 ((volatile uint16_t *)(uintptr_t)FB1_BASE)

void raycaster_init(void);
uint32_t raycaster_poll_input(int (*ready)(void), uint8_t (*read_byte)(void));
void raycaster_tick(void);
void raycaster_render(volatile uint16_t *framebuffer);

static int uart_input_ready(void)
{
    return (REG32(GPU_SYS) & GPU_SYS_RX) != 0;
}

static uint8_t uart_read_input(void)
{
    return REG8(GPU_RX_DATA);
}

int main(void)
{
    volatile uint16_t *back_buffer = FB1;
    raycaster_init();

    for (;;) {
        (void)raycaster_poll_input(uart_input_ready, uart_read_input);

        raycaster_tick();
        raycaster_render(back_buffer);
        gpu_wait_vblank();
        gpu_swap();
        back_buffer = back_buffer == FB1 ? FB0 : FB1;
    }
}
