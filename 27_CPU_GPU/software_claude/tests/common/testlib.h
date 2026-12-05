/* ===========================================================================
 *  testlib.h -- shared helpers for the 27_CPU_GPU GPU validation suite
 * ---------------------------------------------------------------------------
 *  Everything here is built on facilities that already exist and have been
 *  exercised on the physical board:
 *
 *    GPU MMIO window   27_CPU_GPU/cpu_gpu_mmio.sv   (via software/gpu.h)
 *    UART TX           19_CPU/CPU.sv:133  UART_DATA 0x1000_0000, poll STAT bit0
 *                      (same protocol as software/uart_hello)
 *    Button            cpu_gpu_top.sv:216 button_input, 630_000-cycle debounce,
 *                      exposed as a level on CPU 0x1000_001C bit0
 *    UART RX (post-boot) program_loader.sv:215  rx_pop = rx_valid && accept_byte,
 *                      and accept_byte is only set in the loader's receive
 *                      states, so once S_BOOTED is reached every byte lands in
 *                      the GPU window's RX FIFO for the CPU to read.
 *
 *  No RTL is modified and no new GPU instruction is invented.  The only
 *  functions used are the opcodes decoded in
 *  third_party/tang-tiny-gpu/rtl/vdp/gpu.sv:187-193 and wrapped by gpu.h.
 *
 *  IMPORTANT CPU constraint: the image is built -march=rv32i_zicsr and the
 *  build script rejects any M-extension instruction, so this file contains no
 *  '/', '%' or runtime '*' -- decimal output uses repeated subtraction.
 * ==========================================================================*/
#ifndef TESTLIB_H
#define TESTLIB_H

#include <stdint.h>
#include "gpu.h"

/* ---- CPU memory-mapped I/O not covered by gpu.h -------------------------- */
#define UART_DATA_REG    0x10000000u   /* W 8 : transmit one byte            */
#define UART_STAT_REG    0x10000004u   /* R 32: bit0 = transmitter busy      */
#define GPIO_INPUT_REG   0x1000001Cu   /* R 32: bit0 = debounced button      */

/* ---- post-boot UART receive (GPU window) -------------------------------- */
#define UART_RX_DATA_REG   0x00800100u /* R 8 : pop one received byte        */
#define UART_RX_STATUS_REG 0x00800104u /* R 32: bit0 valid, bit1 overrun     */

/* Default on-screen time per test stage: 120 frames == 2 s at 60 Hz. */
#define TL_HOLD_FRAMES   120

/* Stage indicator: a row of small blocks in the bottom-left corner, one per
 * stage of the current test, with the active one lit.  Drawn with FILL_RECT
 * after the pattern so it never hides the thing under test. */
void tl_strip(int idx, int total);

/* -------------------------------------------------------------------------- */
void   tl_init(void);                      /* wait for GPU, bitmap layer on   */
void   tl_banner(const char *app);
void   tl_putc(char c);
void   tl_puts(const char *s);
void   tl_putdec(uint32_t v);
void   tl_hex16(uint16_t v);
void   tl_hex32(uint32_t v);
void   tl_stage(int idx, int total, const char *what);
void   tl_hold(int frames);                /* queue N WAIT_VBLANK commands    */
int    tl_bad(void);                       /* 1 if error or overflow is set   */
void   tl_abort(const char *why);          /* red screen + UART + park        */
int    tl_button(void);                    /* 1 while the button is held      */
int    tl_key(void);                       /* next UART byte, or -1           */

#endif /* TESTLIB_H */
