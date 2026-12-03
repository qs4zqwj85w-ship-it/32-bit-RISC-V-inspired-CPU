/* ============================================================================
 *  sdram_rw_diag.c -- BRAM-resident SDRAM read/write diagnostic
 * ----------------------------------------------------------------------------
 *  PURPOSE
 *  Isolate the physical SDRAM read/write path from SDRAM instruction fetch.
 *  This program runs entirely from the 4 KiB on-chip BRAM at 0x0000_0000 (see
 *  link.ld and start.S), so it never fetches an instruction from SDRAM.  It
 *  reaches SDRAM only through ordinary RV32I loads and stores, which travel
 *  CPU -> 23_SDRAM/sdram_adapter.sv -> 27_CPU_GPU/cpu_mem_adapter.sv ->
 *  sdram_arb_rr -> sdram_ctrl, i.e. the same path the failing applications use.
 *
 *  WHAT IT SEPARATES
 *    1. CPU/BRAM execution ......... the banner appears (before any SDRAM use)
 *    2. SDRAM write path .......... a constant pattern reads back as written
 *    3. SDRAM read capture ........ patterns read back shifted/garbled
 *    4. Lane/bit corruption ....... mask of failing bits in exp^act
 *    5. Intermittent instability .. REPS repetitions, mismatch count kept
 *
 *  WHY THE ADDRESS IS SAFE  (see gpu.h memory map, the integration's own view)
 *    BRAM            0x0000_0000..0x0000_0FFF   4 KiB, this program
 *    FB0             0x0000_1000..               SDRAM word 0, GPU framebuffer
 *    FB1             0x0004_1000..               SDRAM word 0x10000
 *    application     0x0008_0000..               loader image (UART)
 *    register window 0x0080_0000..0x0080_0FFF    MMIO
 *    CPU RAM range   0x0008_0000..0x007F_FFFF    (cpu_mem_adapter.sv:52-54)
 *
 *  The test regions are at 0x0040_0000 and 0x0044_0000: far above the
 *  framebuffers (~0x19A00 words) and the loaded image (~0x1FCFD words), and
 *  far below the MMIO window.  Both are inside cpu_mem_adapter's RAM range.
 *
 *  Address translation for the SDRAM side is fixed by
 *  23_SDRAM/sdram_adapter.sv:188-189   mem_addr = cpu_addr - 0x1000
 *  so 0x0040_0000 -> offset 0x003F_F000 -> SDRAM word 0x000F_FC00, i.e. row
 *  aligned (column 0) at word 0x0FFC00..0x0FFFFF for the 1024-word region.
 *  Because sdram_ctrl maps addr[7:0] = column and addr[9:8] = bank, a
 *  1024-word region covers all four banks of one row.
 *
 *  NO UART LOADER IS INVOLVED: this image is programmed into BRAM by the
 *  separate FPGA build (HOLD_CPU_UNTIL_LOADED = 0).
 * ==========================================================================*/

#include <stdint.h>

/* ---- CPU UART MMIO (19_CPU/CPU.sv: UART_DATA 0x1000_0000, STAT bit0 busy) - */
#define UART_DATA (*(volatile uint8_t  *)(uintptr_t)0x10000000u)
#define UART_STAT (*(volatile uint32_t *)(uintptr_t)0x10000004u)

/* ---- test regions (CPU byte addresses) ---------------------------------- */
#define REGION_A_BASE   0x00400000u          /* SDRAM word 0x0FFC00, row */
#define REGION_A_WORDS  1024u                /* 4 banks x 256 columns     */
#define REGION_B_BASE   0x00440000u          /* SDRAM word 0x10FC00, other row */
#define REGION_B_WORDS  256u

#define REPS            8u                   /* repetitions per pattern   */

#define RA ((volatile uint32_t *)(uintptr_t)REGION_A_BASE)
#define RB ((volatile uint32_t *)(uintptr_t)REGION_B_BASE)

/* ---- results (in BRAM; zeroed by start.S) ------------------------------- */
static uint32_t g_writes;
static uint32_t g_reads;
static uint32_t g_mism;
static uint32_t g_first_addr;
static uint32_t g_first_exp;
static uint32_t g_first_act;
static uint32_t g_patterns;
static uint32_t g_patterns_failed;
static uint32_t g_col;

/* Retained verdict for inspection if UART is unusable:
 * 0 = still running, 1 = pass, 2 = fail.  (Kept at a fixed BRAM symbol; note
 * that cpu_gpu_top.sv does not route CPU state to a pin, so UART is the only
 * externally visible channel in this bitstream.) */
volatile uint32_t g_result;

/* ---- output ------------------------------------------------------------- */

static void putch(char c)
{
    while (UART_STAT & 1u) {   /* CPU UART does not stall: poll bit 0 */
    }
    UART_DATA = (uint8_t)c;
}

static void puts_(const char *s)
{
    while (*s)
        putch(*s++);
}

static void put_hex(uint32_t v)
{
    puts_("0x");
    for (int i = 28; i >= 0; i -= 4) {
        uint32_t d = (v >> i) & 0xFu;
        putch((char)(d < 10u ? ('0' + d) : ('a' + d - 10u)));
    }
}

/* Decimal without division or libgcc: repeated subtraction of powers of ten. */
static void put_dec(uint32_t v)
{
    static const uint32_t p10[7] = { 1000000u, 100000u, 10000u, 1000u,
                                     100u, 10u, 1u };
    uint32_t started = 0u;

    for (uint32_t i = 0u; i < 7u; i++) {
        uint32_t p = p10[i];
        uint32_t d = 0u;
        while (v >= p) {
            v -= p;
            d++;
        }
        if (d || started || p == 1u) {
            putch((char)('0' + d));
            started = 1u;
        }
    }
}

/* ---- bookkeeping -------------------------------------------------------- */

static void record(volatile uint32_t *addr, uint32_t exp, uint32_t act)
{
    g_mism++;
    if (g_mism == 1u) {
        g_first_addr = (uint32_t)(uintptr_t)addr;
        g_first_exp  = exp;
        g_first_act  = act;
    }
}

static void report_pattern(uint32_t mism_in_pattern)
{
    g_patterns++;
    if (mism_in_pattern) {
        g_patterns_failed++;
        putch('F');
    } else {
        putch('.');
    }
    if (++g_col == 16u) {
        putch('\n');
        g_col = 0u;
    }
}

/* ---- one fill + one verify pass over one region ------------------------- */

static void pass_const(volatile uint32_t *b, uint32_t n, uint32_t v)
{
    for (uint32_t i = 0u; i < n; i++) {       /* sw -> 4 SDRAM byte writes */
        b[i] = v;
        g_writes++;
    }
    for (uint32_t i = 0u; i < n; i++) {       /* lw -> 1 SDRAM read        */
        uint32_t a = b[i];
        g_reads++;
        if (a != v)
            record(&b[i], v, a);
    }
}

static uint32_t rep_const(uint32_t v)
{
    uint32_t before = g_mism;
    for (uint32_t r = 0u; r < REPS; r++) {
        pass_const(RA, REGION_A_WORDS, v);
        pass_const(RB, REGION_B_WORDS, v);
    }
    return g_mism - before;
}

/* Deterministic pseudorandom sequence: xorshift32 (shifts and xors only, so no
 * multiplier or libgcc helper is needed on rv32i). */
static uint32_t xs32(uint32_t *s)
{
    uint32_t x = *s;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *s = x;
    return x;
}

static void pass_prng(volatile uint32_t *b, uint32_t n, uint32_t seed)
{
    uint32_t s = seed;
    for (uint32_t i = 0u; i < n; i++) {
        b[i] = xs32(&s);
        g_writes++;
    }
    s = seed;
    for (uint32_t i = 0u; i < n; i++) {
        uint32_t exp = xs32(&s);
        uint32_t act = b[i];
        g_reads++;
        if (act != exp)
            record(&b[i], exp, act);
    }
}

static uint32_t rep_prng(uint32_t seed)
{
    uint32_t before = g_mism;
    for (uint32_t r = 0u; r < REPS; r++) {
        pass_prng(RA, REGION_A_WORDS, seed + r * 0x01000193u);
        pass_prng(RB, REGION_B_WORDS, seed + r * 0x01000193u);
    }
    return g_mism - before;
}

/* Address pattern: word i of the region must hold its own address.  This is the
 * direct test for address aliasing (two addresses landing on one cell). */
static void pass_addr(volatile uint32_t *b, uint32_t n)
{
    uint32_t base = (uint32_t)(uintptr_t)b;

    for (uint32_t i = 0u; i < n; i++) {
        b[i] = base + i * 4u;
        g_writes++;
    }
    for (uint32_t i = 0u; i < n; i++) {
        uint32_t exp = base + i * 4u;
        uint32_t act = b[i];
        g_reads++;
        if (act != exp)
            record(&b[i], exp, act);
    }
}

static uint32_t rep_addr(void)
{
    uint32_t before = g_mism;
    for (uint32_t r = 0u; r < REPS; r++) {
        pass_addr(RA, REGION_A_WORDS);
        pass_addr(RB, REGION_B_WORDS);
    }
    return g_mism - before;
}

/* ---- main --------------------------------------------------------------- */

int main(void)
{
    volatile uint32_t *ra = RA;
    volatile uint32_t *rb = RB;

    g_result = 0u;

    /* Banner FIRST, before any SDRAM access: if this appears, the CPU executed
     * from BRAM and its UART store path works. */
    puts_("\n[diag] BRAM SDRAM RW test\n");
    puts_("[diag] A=");
    put_hex(REGION_A_BASE);
    putch('x');
    put_dec(REGION_A_WORDS);
    puts_(" B=");
    put_hex(REGION_B_BASE);
    putch('x');
    put_dec(REGION_B_WORDS);
    puts_(" reps=");
    put_dec(REPS);
    puts_("\n");

    /* Touch each region once so the first pattern also exercises the
     * very first SDRAM transaction after reset (controller init may still be
     * finishing; the arbiter holds the request until it is serviced). */
    puts_("[diag] first write/read\n");
    ra[0] = 0xA5A5A5A5u;
    g_writes++;
    rb[0] = 0x5A5A5A5Au;
    g_writes++;
    {
        uint32_t a0 = ra[0];
        uint32_t b0 = rb[0];
        g_reads += 2u;
        if (a0 != 0xA5A5A5A5u)
            record(&ra[0], 0xA5A5A5A5u, a0);
        if (b0 != 0x5A5A5A5Au)
            record(&rb[0], 0x5A5A5A5Au, b0);
        puts_("[diag] first exp=0xa5a5a5a5 act=");
        put_hex(a0);
        puts_(" exp=0x5a5a5a5a act=");
        put_hex(b0);
        puts_("\n");
    }

    puts_("[diag] patterns . pass  F fail\n");

    /* 1..4: fixed patterns */
    report_pattern(rep_const(0x00000000u));
    report_pattern(rep_const(0xFFFFFFFFu));
    report_pattern(rep_const(0xAAAAAAAAu));
    report_pattern(rep_const(0x55555555u));

    /* 5..36: walking one */
    for (uint32_t b = 0u; b < 32u; b++)
        report_pattern(rep_const(1u << b));

    /* 37..68: walking zero */
    for (uint32_t b = 0u; b < 32u; b++)
        report_pattern(rep_const(~(1u << b)));

    /* 69: deterministic pseudorandom (data bus, all bits moving) */
    report_pattern(rep_prng(0x12345678u));

    /* 70: address-in-data (aliasing) */
    report_pattern(rep_addr());

    if (g_col != 0u)
        putch('\n');

    puts_("[diag] writes=");
    put_dec(g_writes);
    puts_(" reads=");
    put_dec(g_reads);
    puts_(" mism=");
    put_dec(g_mism);
    puts_(" pat=");
    put_dec(g_patterns);
    puts_(" patfail=");
    put_dec(g_patterns_failed);
    puts_("\n");

    if (g_mism) {
        puts_("[diag] first addr=");
        put_hex(g_first_addr);
        puts_(" exp=");
        put_hex(g_first_exp);
        puts_(" act=");
        put_hex(g_first_act);
        puts_(" diff=");
        put_hex(g_first_exp ^ g_first_act);
        puts_("\n");
        puts_("[diag] RESULT FAIL\n");
        g_result = 2u;
    } else {
        puts_("[diag] RESULT PASS\n");
        g_result = 1u;
    }

    puts_("[diag] result=");
    put_dec(g_result);
    puts_(" done\n");
    return 0;
}
