/* ===========================================================================
 *  m_ext_test -- do the CPU's multiply/divide instructions give the right
 *                answers on the board?
 * ---------------------------------------------------------------------------
 *  For every operand pair in vectors.h (edge cases + random, results computed
 *  on the PC from the RISC-V rules, including divide by zero and
 *  INT_MIN / -1) it runs mul, mulh, mulhsu, mulhu, div, divu, rem and remu
 *  as real instructions (inline asm, so the compiler cannot fold them) and
 *  compares.  Prints the first failures and a final "M PASS" or "M FAIL".
 *  Built rv32im (see build.sh M_APPS).
 * ==========================================================================*/
#include "testlib.h"
#include "vectors.h"

#define OP(name) static uint32_t op_##name(uint32_t a, uint32_t b) { \
        uint32_t r; __asm__ volatile (#name " %0, %1, %2" : "=r"(r) : "r"(a), "r"(b)); return r; }
OP(mul) OP(mulh) OP(mulhsu) OP(mulhu) OP(div) OP(divu) OP(rem) OP(remu)

static uint32_t (*const fn[8])(uint32_t, uint32_t) = {
    op_mul, op_mulh, op_mulhsu, op_mulhu, op_div, op_divu, op_rem, op_remu,
};
static const char *const name[8] = {
    "mul", "mulh", "mulhsu", "mulhu", "div", "divu", "rem", "remu",
};

int main(void)
{
    const volatile uint32_t (*v)[10] = vec;   /* volatile: no constant folding */
    uint32_t fails = 0, i;
    int k;

    tl_puts("\n=== m_ext_test ===\n");
    for (i = 0; i < N_VEC; i++)
        for (k = 0; k < 8; k++) {
            uint32_t got = fn[k](v[i][0], v[i][1]);

            if (got != v[i][2 + k]) {
                if (fails < 12) {
                    tl_puts("  FAIL "); tl_puts(name[k]); tl_putc(' ');
                    tl_hex32(v[i][0]); tl_putc(' '); tl_hex32(v[i][1]);
                    tl_puts(" got "); tl_hex32(got);
                    tl_puts(" want "); tl_hex32(v[i][2 + k]); tl_putc('\n');
                }
                fails++;
            }
        }
    tl_puts("cases: "); tl_putdec(N_VEC * 8);
    tl_puts(" failures: "); tl_putdec(fails); tl_putc('\n');
    tl_puts(fails ? "M FAIL\n" : "M PASS\n");
    for (;;)
        ;
}
