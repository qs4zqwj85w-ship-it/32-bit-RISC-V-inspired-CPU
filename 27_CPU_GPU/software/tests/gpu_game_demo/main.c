/* ===========================================================================
 *  gpu_game_demo -- one-button game (flappy-style), plus an autonomous mode
 * ---------------------------------------------------------------------------
 *  INPUT: this uses only what exists and is simple enough to be reliable.
 *
 *    1. The board button.  cpu_gpu_top.sv:216 instantiates
 *       26_physical_pins/button_input.sv with DEBOUNCE_CYCLES = 630_000
 *       (~10 ms at 63 MHz) and drives CPU GPIO input 0x1000_001C bit0 with
 *       the debounced level.  This is the primary control: press and hold to
 *       flap.  The same level lights LED5.
 *
 *    2. UART keys (best effort, secondary).  Once the loader has verified an
 *       image it parks in S_BOOTED, where program_loader.sv:215
 *       (rx_pop = rx_valid && accept_byte) stops consuming bytes because
 *       accept_byte is only set in S_MAGIC/S_BASE/S_LEN/S_CSUM/S_DATA.
 *       Bytes then reach the CPU through the GPU window's RX FIFO
 *       (0x0080_0100 data, 0x0080_0104 status).  ' ' or 'w' flaps.
 *       This path is present in the RTL but has not been exercised on the
 *       board; it is a convenience, not a requirement.
 *
 *    3. AUTOPILOT.  If no input arrives for 4 s the game plays itself, so the
 *       demo is still a meaningful animation if the button or the UART keys
 *       turn out not to behave as expected.  Any real input takes over again
 *       immediately.
 *
 *  Drawing uses CLEAR, FILL_RECT and DRAW_LINE only -- the same primitives
 *  gpu_demo already proved on this board.  No division, no runtime multiply.
 * ==========================================================================*/
#include "testlib.h"

#define W GPU_SCREEN_W
#define H GPU_SCREEN_H

#define GROUND_Y   210
#define BIRD_X     40
#define BIRD_W     12
#define BIRD_H     10

#define PIPE_N     3
#define PIPE_W     26
#define SPACING    116
#define GAP        72

#define GRAVITY    40          /* 0.156 px per frame^2, 8.8 fixed point */
#define FLAP_VEL  (-900)       /* -3.5 px per frame                   */
#define VMAX       1500        /*  5.8 px per frame                   */
#define PIPE_VEL  (-150)       /* -0.586 px per frame                 */

#define AUTOPILOT_FRAMES  240  /* 4 s with no input                   */

static int32_t bird_y;         /* top edge, 8.8 */
static int32_t bird_vy;
static int32_t pipe_x[PIPE_N];
static int32_t pipe_gap[PIPE_N];
static int32_t gap_mid[PIPE_N];   /* remembered gap centre, for autopilot */

static uint32_t rng_state = 0xB16B00B5u;
static int      score;
static int      crashed;
static int      crash_timer;
static int      idle_frames;
static int      last_button;
static int      best;

static uint32_t rng_next(void)
{
    uint32_t x = rng_state;

    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    rng_state = x;
    return x;
}

/* gap centre in [96, 176] */
static int32_t new_gap(void)
{
    return 96 + (int32_t)((rng_next() >> 8) & 63u) * 2;
}

static void reset_pipes(void)
{
    int i;

    for (i = 0; i < PIPE_N; i++) {
        pipe_x[i]   = (int32_t)(200 + i * SPACING) << 8;
        gap_mid[i]  = new_gap();
        pipe_gap[i] = gap_mid[i];
    }
}

static void reset_game(void)
{
    int i;

    bird_y  = 100 << 8;
    bird_vy = 0;
    score   = 0;
    crashed = 0;
    crash_timer = 0;
    idle_frames = AUTOPILOT_FRAMES + 1;   /* start in autopilot */

    /* spread the gaps so the start is not immediately unfair */
    for (i = 0; i < PIPE_N; i++)
        gap_mid[i] = 120;

    reset_pipes();
    pipe_gap[0] = 120;
    pipe_gap[1] = 120;
    pipe_gap[2] = 120;
}

static void flap(void)
{
    bird_vy = FLAP_VEL;
}

/* ---- input -------------------------------------------------------------- */
static void read_input(void)
{
    int b = tl_button();
    int k;

    /* a fresh press (rising edge) flaps once; holding does not auto-repeat */
    if (b && !last_button) {
        if (!crashed)
            flap();
        idle_frames = 0;
    }
    last_button = b;
    if (b)
        idle_frames = 0;

    for (;;) {
        k = tl_key();
        if (k < 0)
            break;
        idle_frames = 0;
        if (k == ' ' || k == 'w' || k == 'W' || k == 'j' || k == 'J' ||
            k == 'k' || k == 'K') {
            if (!crashed)
                flap();
        }
    }
}

/* ---- simulation --------------------------------------------------------- */
static void update(void)
{
    int i;

    if (crashed) {
        if (--crash_timer <= 0)
            reset_game();
        return;
    }

    /* autopilot: aim for the gap centre of the nearest pipe ahead of the
     * bird.  Only used while no input has arrived for AUTOPILOT_FRAMES. */
    if (idle_frames > AUTOPILOT_FRAMES) {
        int32_t target = 120;
        int32_t bestd  = 0x7FFFFFFF;
        int     i2;

        for (i2 = 0; i2 < PIPE_N; i2++) {
            int32_t px = pipe_x[i2] >> 8;

            if (px + PIPE_W > BIRD_X) {
                int32_t d = px - BIRD_X;

                if (d < bestd) {
                    bestd  = d;
                    target = gap_mid[i2];
                }
            }
        }
        if ((bird_y >> 8) + BIRD_H > target + 4)
            flap();
    } else {
        idle_frames++;
    }

    /* physics */
    bird_vy += GRAVITY;
    if (bird_vy > VMAX)
        bird_vy = VMAX;
    bird_y += bird_vy;

    if (bird_y < 0) {
        bird_y = 0;
        bird_vy = 0;
    }
    if (bird_y > ((int32_t)(GROUND_Y - BIRD_H) << 8)) {
        crashed = 1;
        crash_timer = 40;
        if (score > best)
            best = score;
        return;
    }

    /* pipes */
    for (i = 0; i < PIPE_N; i++) {
        int32_t px;

        pipe_x[i] += PIPE_VEL;

        px = pipe_x[i] >> 8;
        if (px < -(PIPE_W + 8)) {
            /* wrap to the right of the right-most pipe */
            int32_t rightmost = pipe_x[0];
            int j;

            for (j = 1; j < PIPE_N; j++)
                if (pipe_x[j] > rightmost)
                    rightmost = pipe_x[j];

            pipe_x[i]  = rightmost + ((int32_t)SPACING << 8);
            gap_mid[i] = new_gap();
            pipe_gap[i] = gap_mid[i];
            px = pipe_x[i] >> 8;
        }

        /* scoring: the pipe's leading edge just passed the bird */
        if (px + PIPE_W == BIRD_X)
            score++;

        /* collision */
        if (px < BIRD_X + BIRD_W && px + PIPE_W > BIRD_X) {
            int32_t top    = (pipe_gap[i] - (GAP / 2)) << 8;
            int32_t bottom = (pipe_gap[i] + (GAP / 2)) << 8;

            if (bird_y < top || (bird_y + (BIRD_H << 8)) > bottom) {
                crashed = 1;
                crash_timer = 40;
                if (score > best)
                    best = score;
                return;
            }
        }
    }
}

/* ---- rendering ---------------------------------------------------------- */
static void render(void)
{
    int i;

    if (crashed) {
        gpu_clear(0xF800u);
        gpu_fill_rect(100, 100, 120, 40, 0xFFFFu);
        gpu_fill_rect(110, 110, 100, 20, 0xF800u);
        gpu_swap();
        return;
    }

    /* sky and ground */
    gpu_clear(0x0C7Fu);
    gpu_fill_rect(0, GROUND_Y, W, H - GROUND_Y, 0x32A6u);
    gpu_fill_rect(0, GROUND_Y, W, 2, 0x0660u);

    /* pipes: two rectangles each, above and below the gap */
    for (i = 0; i < PIPE_N; i++) {
        int px = pipe_x[i] >> 8;
        int top_end = pipe_gap[i] - (GAP / 2);
        int bot_start = pipe_gap[i] + (GAP / 2);

        if (px > W || px + PIPE_W < 0)
            continue;

        if (top_end > 0)
            gpu_fill_rect(px, 0, PIPE_W, top_end, 0x07E0u);
        if (bot_start < GROUND_Y)
            gpu_fill_rect(px, bot_start, PIPE_W, GROUND_Y - bot_start, 0x07E0u);

        /* lip on each pipe end */
        if (top_end > 0)
            gpu_fill_rect(px - 2, top_end - 6, PIPE_W + 4, 6, 0x07A0u);
        if (bot_start < GROUND_Y)
            gpu_fill_rect(px - 2, bot_start, PIPE_W + 4, 6, 0x07A0u);
    }

    /* bird: body + wing + beak, all rectangles */
    {
        int by = bird_y >> 8;

        gpu_fill_rect(BIRD_X, by, BIRD_W, BIRD_H, 0xFFE0u);
        gpu_fill_rect(BIRD_X + 3, by + 3, 5, 4, 0xFC00u);
        gpu_fill_rect(BIRD_X + BIRD_W, by + 3, 4, 3, 0xF800u);
        gpu_fill_rect(BIRD_X + BIRD_W - 4, by + 2, 2, 2, 0x0000u);
    }

    /* score: one 8x8 block per point, capped at 24 so it stays on screen */
    for (i = 0; i < score && i < 24; i++)
        gpu_fill_rect(4 + i * 10, 4, 7, 7, 0xFFFFu);

    /* best score: a dim bar underneath */
    for (i = 0; i < best && i < 24; i++)
        gpu_fill_rect(4 + i * 10, 14, 7, 3, 0xC618u);

    gpu_swap();
}

int main(void)
{
    tl_init();
    tl_banner("gpu_game_demo");
    tl_puts("  one-button flappy game.  Press and hold the button to flap.\n");
    tl_puts("  UART keys ' ' or 'w' also flap (untested path).\n");
    tl_puts("  No input for 4 s: autopilot takes over.\n");

    reset_game();
    best = 0;
    last_button = 0;

    for (;;) {
        if (tl_bad())
            tl_abort("error or overflow during the game");

        read_input();
        update();
        render();
        gpu_wait_vblank();
    }
}
