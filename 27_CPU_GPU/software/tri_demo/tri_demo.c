/* ===========================================================================
 *  tri_demo.c -- minimal example of the filled-triangle command
 * ---------------------------------------------------------------------------
 *  Draws one triangle into the off-screen framebuffer and shows it.
 *
 *  Build it exactly like gpu_demo (same start.S and link.ld; the entry point
 *  start.S calls is gpu_demo_main):
 *
 *      copy ../gpu_demo/{start.S,link.ld,build.sh} and replace gpu_demo.c by
 *      this file, or just paste the three gpu_* calls into your own program.
 *
 *  No RISC-V compiler at hand?  make_tri_demo_hex.py in this directory writes
 *  a ready-to-load image (tri_demo.hex) of a slightly larger triangle scene
 *  without one.
 * ===========================================================================
 */
#include "gpu.h"

void gpu_demo_main(void)
{
    /* wait for the SDRAM controller, as every GPU program does */
    while (!(gpu_sys() & GPU_SYS_INIT))
        ;

    gpu_clear(gpu_rgb565(0, 0, 64));                  /* dark blue background */

    /* three screen-space vertices (pixels, y down) and one RGB565 colour;
     * any winding, any coordinates (off-screen parts are simply not drawn) */
    gpu_triangle(160,  20,                            /* x0, y0 */
                 290, 210,                            /* x1, y1 */
                  30, 180,                            /* x2, y2 */
                 gpu_rgb565(255, 200, 0));

    gpu_swap();                                       /* show the frame       */
    gpu_wait_idle();                                  /* busy until drawn     */

    for (;;)
        ;
}
