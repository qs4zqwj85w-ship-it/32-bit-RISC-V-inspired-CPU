/* Test program for sim/tb_cpu_gpu_path.sv.
 *
 * It is linked at CPU address 0x0008_0000 (SDRAM), so every instruction fetch
 * below is an SDRAM fetch through cpu_mem_adapter / sdram_arb_rr.  The 4-byte
 * BRAM stub in boot.S jumps here.
 *
 * Every check the C code performs is reported to the testbench through the
 * CPU's uart_wr_en / uart_wr_data port (the UART module itself is not part of
 * the testbench), and through the value left in a0.
 */
#define REG32(a)  (*(volatile unsigned int  *)(a))
#define REG8(a)   (*(volatile unsigned char *)(a))

#define UART_TX    0x10000000u

#define GPU_CMD   0x00800000u   /* word: push one command word into the FIFO */
#define GPU_STAT  0x00800004u   /* word: busy / error / overflow            */
#define GPU_SYS   0x00800008u   /* word: init done / PLL / FIFO ready / ...  */
#define GPU_SEL   0x0080000Cu   /* byte: select a GPU byte register          */
#define GPU_DATA  0x00800010u   /* byte: read or write that register         */

volatile unsigned int src[4];
volatile unsigned int dst[2];

int main(void)
{
    unsigned int s, t, sys, bg;
    int i;

    /* ---- SDRAM data path ---- */
    src[0] = 0x11223344u;
    src[1] = 0x55667788u;
    s      = src[0] + src[1];        /* 0x6688AACC */
    dst[0] = s;
    dst[1] = src[0] ^ 0xFFFFFFFFu;   /* 0xEEDDCCBB */

    /* ---- GPU byte register write through the register window ---- */
    REG8(GPU_SEL)  = 0x48u;          /* BG_COLOR low byte */
    REG8(GPU_DATA) = 0x1Fu;

    /* ---- one 32-bit command word: CLEAR with colour 0x001F ---- */
    REG32(GPU_CMD) = 0x0100001Fu;

    /* ---- MMIO read path ---- */
    sys = REG32(GPU_SYS);            /* init | PLL | FIFO ready == 0x07 */
    REG8(UART_TX) = (unsigned char)(sys & 0xFFu);

    REG8(GPU_SEL) = 0x48u;
    bg = REG32(GPU_DATA);            /* read-back of BG_COLOR low byte */
    REG8(UART_TX) = (unsigned char)(bg & 0xFFu);

    /* ---- report the SDRAM arithmetic result ---- */
    t = dst[0] + dst[1];             /* 0x55667787 */
    for (i = 0; i < 4; i++)
        REG8(UART_TX) = (unsigned char)((t >> (8 * i)) & 0xFFu);

    return 0;
}
