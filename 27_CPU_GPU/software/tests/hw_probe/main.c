/* hw_probe -- print the status registers step by step, to see where a
 * bitstream stops responding.  Every step prints before and after, so the last
 * line on the serial port names the operation that hung. */
#include "testlib.h"

static void show(const char *what)
{
    tl_puts(what);
    tl_puts(" sys=");  tl_hex32(gpu_sys());
    tl_puts(" gpu=");  tl_hex32(gpu_status());
    tl_puts(" rx=");   tl_hex32(REG32(UART_RX_STATUS_REG));
    tl_puts(" ard=");  tl_hex32(REG32(ARD_RX_STATUS));
    tl_putc('\n');
}

static void spin(volatile uint32_t n) { while (n--) ; }

int main(void)
{
    int i;

    tl_puts("\n=== hw_probe ===\n");
    show("start     ");
    tl_init();
    show("after init");
    gpu_clear((uint16_t)0x07E0u);
    show("clear sent");
    gpu_wait_idle();
    show("clear done");
    gpu_wait_vblank();
    show("vbl sent  ");
    for (i = 0; i < 5; i++) {
        spin(200000);
        show("  poll    ");
    }
    gpu_wait_idle();
    show("vbl done  ");
    tl_hold(60);
    show("hold sent ");
    gpu_wait_idle();
    show("hold done ");
    tl_puts("PROBE END\n");
    for (;;)
        ;
}
