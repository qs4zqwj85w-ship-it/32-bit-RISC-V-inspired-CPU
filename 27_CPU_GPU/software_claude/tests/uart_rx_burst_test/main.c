/* ===========================================================================
 *  uart_rx_burst_test -- does the receive queue hold a burst while the CPU is
 *                        busy?
 * ---------------------------------------------------------------------------
 *  Protocol (driven by tools/rx_burst_check.py):
 *
 *    board:  "READY\n"
 *    host :  N bytes, byte i = (3 + 7*i) & 0xFF, sent back to back
 *    board:  on the first byte, deliberately does NOT read for a while (a
 *            stand-in for "the CPU is busy drawing a frame"), then drains the
 *            queue and prints
 *                got=<bytes read> bad=<wrong values> peak=<queue level before
 *                draining> overrun=<0|1>
 *            and goes back to READY.
 *
 *  With the 512-byte queue of uart_rx_fifo.sv a 400-byte burst must come back
 *  as  got=400 bad=0 peak=400 overrun=0.  The old one-byte receiver would
 *  report got=1 or 2 and overrun=1.  A single byte (a key press) must report
 *  got=1 bad=0 overrun=0.
 * ==========================================================================*/
#include "testlib.h"

static void delay(volatile uint32_t n)
{
    while (n--)
        ;
}

int main(void)
{
    tl_puts("\n=== uart_rx_burst_test ===\n");

    for (;;) {
        uint32_t n = 0, bad = 0, peak;
        uint8_t  expect = 3;

        tl_puts("READY\n");

        while (!(REG32(UART_RX_STATUS_REG) & 1u))
            ;
        delay(400000);                           /* busy: nobody reads the UART */
        peak = REG32(UART_RX_STATUS_REG) >> 16;  /* bytes waiting in the queue  */

        for (;;) {
            if (REG32(UART_RX_STATUS_REG) & 1u) {
                uint8_t b = REG8(UART_RX_DATA_REG);
                if (b != expect)
                    bad++;
                expect = (uint8_t)(expect + 7u);
                n++;
            } else {
                delay(20000);                    /* is the burst really over?  */
                if (!(REG32(UART_RX_STATUS_REG) & 1u))
                    break;
            }
        }

        tl_puts("got=");      tl_putdec(n);
        tl_puts(" bad=");     tl_putdec(bad);
        tl_puts(" peak=");    tl_putdec(peak);
        tl_puts(" overrun="); tl_putdec((REG32(UART_RX_STATUS_REG) >> 1) & 1u);
        tl_puts("\n");
    }
}
