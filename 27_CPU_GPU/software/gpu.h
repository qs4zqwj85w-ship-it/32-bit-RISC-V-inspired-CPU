/* ===========================================================================
 *  gpu.h -- host driver for the reduced 2D Tiny GPU behind the CPU's MMIO
 *           window, for 27_CPU_GPU/cpu_gpu_top.sv
 * ---------------------------------------------------------------------------
 *  This header is new; no existing software file is modified.  It only uses
 *  the register window implemented in 27_CPU_GPU/cpu_gpu_mmio.sv and the
 *  command word format decoded by third_party/tang-tiny-gpu/rtl/vdp/gpu.sv.
 *
 *  Addresses are CPU byte addresses (what the RV32I code sees).  The SDRAM
 *  offsets the GPU itself uses are 0x7F000 lower; see GPU_extension.md section 2.
 *
 *  Every helper polls or blocks on hardware back-pressure, so no command word
 *  is ever dropped:
 *    - a command word write to GPU_CMD stalls the CPU until the GPU command
 *      FIFO has room (cpu_gpu_mmio drives `done` only after ext_ready),
 *    - byte register writes are single-cycle.
 * ===========================================================================
 */
#ifndef GPU_H
#define GPU_H

#include <stdint.h>

#define REG8(a)    (*(volatile uint8_t  *)(uintptr_t)(a))
#define REG16(a)   (*(volatile uint16_t *)(uintptr_t)(a))
#define REG32(a)   (*(volatile uint32_t *)(uintptr_t)(a))

/* ---- CPU memory map (see GPU_extension.md section 2) -------------------- */
#define BRAM_BASE       0x00000000u   /* 4 KiB private BRAM, boot stub      */
#define FB0_BASE        0x00001000u   /* GPU framebuffer 0 (SDRAM offset 0) */
#define FB1_BASE        0x00041000u   /* GPU framebuffer 1 (offset 0x40000) */
#define CPU_RAM_BASE    0x00080000u   /* program / data                     */
#define CPU_RAM_SIZE    0x00780000u   /* 7.5 MiB                            */

/* ---- GPU register window (1 KiB, MMIO, uncached) ------------------------ */
#define GPU_BASE        0x00800000u

#define GPU_CMD         0x00800000u   /* W 32: push one command word        */
#define GPU_STATUS      0x00800004u   /* R 32: {overflow, error, busy}      */
#define GPU_SYS         0x00800008u   /* R 32: see GPU_SYS_* below          */
#define GPU_SEL         0x0080000Cu   /* W  8: select a GPU byte register   */
#define GPU_DATA        0x00800010u   /* R/W 8: that register               */
#define GPU_CMD_FLUSH   0x00800014u   /* W  8: drop pending command words   */
#define GPU_RX_DATA     0x00800100u   /* R  8: UART received byte           */
#define GPU_RX_STATUS   0x00800104u   /* R 32: [31:16] bytes queued,
                                       *       bit1 overrun, bit0 valid     */

/* Second serial port: external host (e.g. an Arduino) on pins ard_rx/ard_tx,
 * 500000 baud 8N1 by default (ARD_BAUD in cpu_gpu_top.sv). */
#define ARD_RX_DATA     0x00800110u   /* R  8: pop one received byte        */
#define ARD_RX_STATUS   0x00800114u   /* R 32: same layout as GPU_RX_STATUS */
#define ARD_TX_DATA     0x00800118u   /* W  8: send one byte                */
#define ARD_TX_STATUS   0x0080011Cu   /* R 32: bit0 transmitter busy        */

#define RX_ST_VALID     0x01u         /* a byte is waiting                  */
#define RX_ST_OVERRUN   0x02u         /* queue overflowed (sticky to reset) */
#define RX_QUEUE_DEPTH  512u          /* bytes each receive queue holds     */

#define GPU_SYS_INIT    0x01u         /* SDRAM controller initialised       */
#define GPU_SYS_PLL     0x02u         /* PLLs locked                        */
#define GPU_SYS_READY   0x04u         /* command FIFO has room              */
#define GPU_SYS_RX      0x08u         /* a UART byte is waiting             */
#define GPU_SYS_RXOVR   0x10u         /* UART receive overrun               */

#define GPU_ST_BUSY     0x01u
#define GPU_ST_ERROR    0x02u
#define GPU_ST_OVERFLOW 0x04u

/* ---- GPU byte registers reachable through GPU_SEL / GPU_DATA ------------
 * Addresses are the GPU's own 7-bit register addresses (gpu.sv).  Only the
 * ones that exist without vdp_regs / mem_test are listed. */
#define GPU_REG_STATUS      0x40u     /* {overflow, error, busy}           */
#define GPU_REG_FREE_LO     0x41u     /* free FIFO words, low byte         */
#define GPU_REG_FREE_HI     0x42u
#define GPU_REG_FB_BASE_LO  0x44u     /* framebuffer base, 13-bit words    */
#define GPU_REG_FB_BASE_HI  0x45u
#define GPU_REG_DRAW_LO     0x46u     /* draw base, 13-bit words           */
#define GPU_REG_DRAW_HI     0x47u
#define GPU_REG_BG_COLOR_LO 0x48u     /* background (RGB565)               */
#define GPU_REG_BG_COLOR_HI 0x49u
#define GPU_REG_LAYER_CTRL  0x4Au
#define GPU_REG_BITMAP_KEY_LO 0x4Cu   /* colour-key for the bitmap layer   */
#define GPU_REG_BITMAP_KEY_HI 0x4Du
/* Do not use 0x30: cpu_gpu_mmio reserves it, because that is the GPU's own
 * byte-serial command assembler, which silently drops words when full. */

/* ---- command opcodes (gpu.sv) ------------------------------------------- */
#define OP_NOP          0x00u
#define OP_CLEAR        0x01u         /* 0 args, colour in head            */
#define OP_FILL_RECT    0x02u         /* arg0 = {y,x}, arg1 = {h,w}        */
#define OP_SWAP         0x03u         /* 0 args, swaps fb_base/draw_base   */
#define OP_UPLOAD       0x04u         /* arg0 = address, then N data words */
#define OP_POINT        0x05u         /* arg0 = {y,x}                      */
#define OP_DRAW_LINE    0x06u         /* arg0 = {y0,x0}, arg1 = {y1,x1}    */
#define OP_CLIP         0x07u         /* arg0 = {y0,x0}, arg1 = {y1,x1}    */
#define OP_BLIT         0x08u         /* arg0 src, arg1 {h,w}, arg2 {dy,dx},
                                       * arg3 {st_stride, stride}          */
#define OP_REG_WRITE    0x09u         /* flags_raw = index, colour = value */
#define OP_WAIT_LINE    0x0Au         /* colour[7:0] = line                */
#define OP_WAIT_VBLANK  0x0Bu         /* colour[0] = also wait for mark    */
#define OP_TRIANGLE     0x20u         /* arg0..2 = {y,x} of the 3 vertices  */

/* Triangle vertex coordinates are signed 16-bit pixel coordinates.  Every
 * value is legal; whatever falls outside the screen (or the CLIP rectangle)
 * is simply not drawn. */
#define GPU_TRI_COORD_MIN  (-32768)
#define GPU_TRI_COORD_MAX  32767

#define GPU_SCREEN_W    320
#define GPU_SCREEN_H    240

/* ---- head word: [31:24] op, [23:16] flags_raw, [19:16] flags,
 *                  [15:0] colour                                           */
static inline uint32_t gpu_head(uint8_t op, uint16_t color, uint8_t flags)
{
    return ((uint32_t)op << 24) | ((uint32_t)flags << 16) | color;
}

static inline uint16_t gpu_rgb565(uint8_t r, uint8_t g, uint8_t b)
{
    return (uint16_t)(((r & 0xF8u) << 8) | ((g & 0xFCu) << 3) | (b >> 3));
}

/* ---- command submission ------------------------------------------------- */
static inline void gpu_push(uint32_t word)
{
    REG32(GPU_CMD) = word;            /* stalls until the FIFO has room */
}

static inline uint32_t gpu_status(void) { return REG32(GPU_STATUS); }
static inline uint32_t gpu_sys(void)    { return REG32(GPU_SYS); }

static inline void gpu_wait_idle(void)
{
    while (gpu_status() & GPU_ST_BUSY)
        ;
}

static inline void gpu_flush(void) { REG8(GPU_CMD_FLUSH) = 1u; }

/* ---- serial input ---------------------------------------------------------
 * Both receivers queue up to 512 bytes in hardware, so the program does not
 * have to read a byte before the next one arrives: poll when convenient (for
 * example once per frame) and take what is there.
 *   pc_*   the USB serial port (keys typed on the PC, after the program loaded)
 *   ard_*  the second port (Arduino)
 * *_getc() returns the next byte, or -1 if none is waiting. */
static inline uint32_t pc_rx_count(void)  { return REG32(GPU_RX_STATUS) >> 16; }
static inline uint32_t ard_rx_count(void) { return REG32(ARD_RX_STATUS) >> 16; }

static inline int pc_getc(void)
{
    return (REG32(GPU_RX_STATUS) & RX_ST_VALID) ? (int)REG8(GPU_RX_DATA) : -1;
}

static inline int ard_getc(void)
{
    return (REG32(ARD_RX_STATUS) & RX_ST_VALID) ? (int)REG8(ARD_RX_DATA) : -1;
}

/* Send one byte to the Arduino (waits for the transmitter to be free). */
static inline void ard_putc(uint8_t c)
{
    while (REG32(ARD_TX_STATUS) & 1u)
        ;
    REG8(ARD_TX_DATA) = c;
}

/* ---- byte registers ----------------------------------------------------- */
static inline void gpu_reg_write(uint8_t idx, uint8_t value)
{
    REG8(GPU_SEL)  = idx;
    REG8(GPU_DATA) = value;
}

static inline uint8_t gpu_reg_read(uint8_t idx)
{
    REG8(GPU_SEL) = idx;
    return REG8(GPU_DATA);
}

static inline void gpu_bg_color(uint16_t c)
{
    gpu_reg_write(GPU_REG_BG_COLOR_LO, (uint8_t)(c & 0xFFu));
    gpu_reg_write(GPU_REG_BG_COLOR_HI, (uint8_t)(c >> 8));
}

/* ---- drawing commands --------------------------------------------------- */
static inline void gpu_clear(uint16_t color)
{
    gpu_push(gpu_head(OP_CLEAR, color, 0));
}

static inline void gpu_fill_rect(int x, int y, int w, int h, uint16_t color)
{
    gpu_push(gpu_head(OP_FILL_RECT, color, 0));
    gpu_push((uint32_t)(uint16_t)y << 16 | (uint16_t)x);
    gpu_push((uint32_t)(uint16_t)h << 16 | (uint16_t)w);
}

static inline void gpu_point(int x, int y, uint16_t color)
{
    gpu_push(gpu_head(OP_POINT, color, 0));
    gpu_push((uint32_t)(uint16_t)y << 16 | (uint16_t)x);
}

static inline void gpu_line(int x0, int y0, int x1, int y1, uint16_t color)
{
    gpu_push(gpu_head(OP_DRAW_LINE, color, 0));
    gpu_push((uint32_t)(uint16_t)y0 << 16 | (uint16_t)x0);
    gpu_push((uint32_t)(uint16_t)y1 << 16 | (uint16_t)x1);
}

/* Flat-colour filled triangle from three screen-space vertices (already
 * projected: the GPU does no camera or perspective maths).
 *
 *   word 0  {0x20, 0x00, colour}     RGB565 colour in [15:0], [23:16] must be 0
 *   word 1  {y0, x0}                 signed 16-bit each, y in [31:16]
 *   word 2  {y1, x1}
 *   word 3  {y2, x2}
 *
 * - The vertices may be given in either winding order.
 * - Coordinates may be anywhere in -32768..32767; only the part inside the
 *   screen (and the CLIP rectangle) is drawn, so off-screen vertices are safe.
 * - A zero-area triangle (three points on one line) draws nothing.
 * - A pixel is filled when its centre (x + 0.5, y + 0.5) is inside; a centre
 *   exactly on an edge belongs to the triangle only for a top or left edge.
 *   Two triangles that share an edge therefore meet with no gap and no pixel
 *   drawn twice, which is what a mesh needs.
 * - Like every command it is queued: it runs in order with CLEAR, SWAP, ...
 *   and GPU_STATUS stays busy until it has been drawn (gpu_wait_idle()).
 */
static inline void gpu_triangle(int x0, int y0, int x1, int y1,
                                int x2, int y2, uint16_t color)
{
    gpu_push(gpu_head(OP_TRIANGLE, color, 0));
    gpu_push((uint32_t)(uint16_t)y0 << 16 | (uint16_t)x0);
    gpu_push((uint32_t)(uint16_t)y1 << 16 | (uint16_t)x1);
    gpu_push((uint32_t)(uint16_t)y2 << 16 | (uint16_t)x2);
}

static inline void gpu_clip(int x0, int y0, int x1, int y1)
{
    gpu_push(gpu_head(OP_CLIP, 0, 0));
    gpu_push((uint32_t)(uint16_t)y0 << 16 | (uint16_t)x0);
    gpu_push((uint32_t)(uint16_t)y1 << 16 | (uint16_t)x1);
}

/* stride is in words (0 = width), transparent flags land in the head */
static inline void gpu_blit(uint32_t src_word_addr, int w, int h,
                            int dx, int dy, uint16_t stride, uint8_t flags)
{
    gpu_push(gpu_head(OP_BLIT, 0, flags));
    gpu_push(src_word_addr);
    gpu_push((uint32_t)(uint16_t)h << 16 | (uint16_t)w);
    gpu_push((uint32_t)(uint16_t)dy << 16 | (uint16_t)dx);
    gpu_push((uint32_t)stride);
}

/* Upload `words` 32-bit words from `src` into SDRAM at `dst_word_addr`.
 * The count lives in the head word's low 24 bits, so the GUI/host must split
 * larger images into chunks of at most 0x00FF_FFFF words (always far more
 * than one frame).  Each data word is one command push, which is why the
 * transfer is back-pressured but relatively slow: use it for assets and
 * sprites, not for per-frame pixel work (draw those on the CPU and blit). */
static inline void gpu_upload(uint32_t dst_word_addr, const uint32_t *src,
                              uint32_t words)
{
    gpu_push((((uint32_t)OP_UPLOAD) << 24) | (words & 0x00FFFFFFu));
    gpu_push(dst_word_addr);
    for (uint32_t i = 0; i < words; i++)
        gpu_push(src[i]);
}

static inline void gpu_wait_vblank(void)
{
    gpu_push(gpu_head(OP_WAIT_VBLANK, 0, 0));
}

static inline void gpu_wait_line(int line)
{
    gpu_push(gpu_head(OP_WAIT_LINE, (uint16_t)line, 0));
}

/* Double buffering: the GPU starts with fb_base = 0, draw_base = 256 (words),
 * i.e. framebuffer 0 at SDRAM byte 0 and framebuffer 1 at 0x40000.  SWAP
 * exchanges them, which is the whole double-buffer mechanism. */
static inline void gpu_swap(void)
{
    gpu_push(gpu_head(OP_SWAP, 0, 0));
}

#endif /* GPU_H */
