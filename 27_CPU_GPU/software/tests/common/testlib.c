/* ===========================================================================
 *  testlib.c -- shared helpers for the 27_CPU_GPU GPU validation suite
 *  See testlib.h for the interfaces used and where each one comes from.
 * ==========================================================================*/
#include "testlib.h"

/* --------------------------------------------------------------------------
 *  UART output.  The CPU does not stall a UART store (CPU.sv:202 is a
 *  one-cycle write pulse) and the top level starts the transmitter only when
 *  it is idle, so a byte written while busy is dropped.  Poll STAT bit0 first,
 *  exactly as software/uart_hello does.
 * ------------------------------------------------------------------------*/
void tl_putc(char c)
{
    while (REG32(UART_STAT_REG) & 1u)
        ;
    REG8(UART_DATA_REG) = (uint8_t)c;
}

void tl_puts(const char *s)
{
    while (*s)
        tl_putc(*s++);
}

/* Decimal without '/' or '%' (no M extension in the image). */
void tl_putdec(uint32_t v)
{
    char     buf[10];
    int      n = 0;

    if (v == 0) {
        tl_putc('0');
        return;
    }
    while (v != 0) {
        uint32_t rem = v;
        uint32_t quo = 0;

        while (rem >= 10u) {
            rem -= 10u;
            quo++;
        }
        buf[n++] = (char)('0' + rem);
        v = quo;
        if (n == (int)sizeof buf)
            break;
    }
    while (n > 0)
        tl_putc(buf[--n]);
}

void tl_hex16(uint16_t v)
{
    static const char hx[17] = "0123456789abcdef";
    int i;

    tl_puts("0x");
    for (i = 12; i >= 0; i -= 4)
        tl_putc(hx[(v >> i) & 0xFu]);
}

void tl_hex32(uint32_t v)
{
    static const char hx[17] = "0123456789abcdef";
    int i;

    tl_puts("0x");
    for (i = 28; i >= 0; i -= 4)
        tl_putc(hx[(v >> i) & 0xFu]);
}

/* --------------------------------------------------------------------------
 *  Startup: block until the SDRAM controller has finished its power-on
 *  initialisation and both PLLs report lock, then enable the bitmap layer.
 *  gpu.sv resets layer_ctrl to 6'b000001 anyway, but writing it makes the
 *  intent explicit and proves REG_WRITE works before anything is drawn.
 * ------------------------------------------------------------------------*/
void tl_init(void)
{
    while ((gpu_sys() & (GPU_SYS_INIT | GPU_SYS_PLL)) !=
           (GPU_SYS_INIT | GPU_SYS_PLL))
        ;

    gpu_reg_write(GPU_REG_LAYER_CTRL, 0x01);   /* bitmap layer on */
    gpu_bg_color(0x0000);                      /* black fill      */
    gpu_wait_idle();
}

void tl_banner(const char *app)
{
    tl_puts("\n=== ");
    tl_puts(app);
    tl_puts(" ===\n");
}

void tl_stage(int idx, int total, const char *what)
{
    tl_puts("  s");
    tl_putdec((uint32_t)idx);
    tl_putc('/');
    tl_putdec((uint32_t)total);
    tl_putc(' ');
    tl_puts(what);
    tl_putc('\n');

    if (tl_bad()) {
        tl_puts("  !! GPU status was bad before this stage\n");
        tl_hex32(gpu_status());
        tl_putc('\n');
    }
}

void tl_strip(int idx, int total)
{
    int k;

    if (total > 16)
        total = 16;

    for (k = 0; k < total; k++) {
        uint16_t c = (k == idx) ? (uint16_t)0xFFFFu : (uint16_t)0x2104u;
        gpu_fill_rect(2 + k * 10, 231, 8, 7, c);
    }
}

/* Queue `frames` WAIT_VBLANK commands.  The GPU executes one per frame, and
 * the command FIFO back-pressures the CPU once 512 words are queued, so this
 * is a hardware-timed hold rather than a calibrated CPU busy loop.  It also
 * exercises OP_WAIT_VBLANK on every single stage of every test. */
void tl_hold(int frames)
{
    int i;

    for (i = 0; i < frames; i++)
        gpu_wait_vblank();
}

int tl_bad(void)
{
    return (gpu_status() & (GPU_ST_ERROR | GPU_ST_OVERFLOW)) != 0u;
}

/* A stuck error/overflow bit would leave the picture static, so report it on
 * both channels and park on a red field rather than spin silently. */
void tl_abort(const char *why)
{
    tl_puts("\n!! GPU FAILURE: ");
    tl_puts(why);
    tl_puts(" status=");
    tl_hex32(gpu_status());
    tl_puts(" sys=");
    tl_hex32(gpu_sys());
    tl_putc('\n');

    gpu_clear((uint16_t)0xF800u);   /* red */
    gpu_swap();
    for (;;)
        ;
}

int tl_button(void)
{
    return (int)(REG32(GPIO_INPUT_REG) & 1u);
}

/* Reading RX_DATA pops the byte; the status register says whether one is
 * waiting.  Bit1 (overrun) is left for the caller to notice -- a game only
 * cares that input still arrives. */
int tl_key(void)
{
    if (REG32(UART_RX_STATUS_REG) & 1u)
        return (int)REG8(UART_RX_DATA_REG);
    return -1;
}
