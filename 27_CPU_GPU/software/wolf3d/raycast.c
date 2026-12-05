/* ===========================================================================
 *  raycast.c -- bounded-map DDA raycaster, integer only, no MMIO
 * ---------------------------------------------------------------------------
 *  Compiled unchanged for the RV32IM image and for the host test.  Its own
 *  independent implementation: no code or data from id-Software/wolf3d or from
 *  sysprog21/raycaster.
 *
 *  ARITHMETIC
 *  ----------
 *  The image is built -march=rv32im: the CPU (22_M_Extension) multiplies and
 *  divides in hardware, so mul16(), rc_imul(), rc_mul_fix() are single MUL /
 *  MULH instructions and 1/x is one DIVU (verified on the board by
 *  software/tests/m_ext_test).  sin/cos stay a 65-entry quarter-wave Q15
 *  table with linear interpolation (max error ~2 LSB of 32767).
 *
 *  ALGORITHM
 *  ---------
 *  Classic grid DDA.  Per column the ray direction comes from the angle
 *  table, deltaDist = 1/|dir| is one reciprocal lookup, and the traversal
 *  compares accumulating sideDist values until a solid cell is found.  The
 *  hit distance is Euclidean, so it is multiplied by cos(column offset) to get
 *  the perpendicular distance (see raycast.h).
 * ==========================================================================*/
#include "raycast.h"

/* --------------------------------------------------------------------------
 *  Tables.  Generated once, offline, by
 *      sin_tab[i]   = round(32767 * sin(pi/2 * i/64))                 i=0..64
 *  i.e. a quarter sine wave in Q15.
 * ------------------------------------------------------------------------*/
/* 66 entries: sin_interp(j) reads tab[idx+1], and j reaches 256 (idx 64,
 * fraction 0) whenever a ray angle lands exactly on an axis, so the table
 * carries one padding entry equal to sin(90 deg) rather than running off the
 * end. */
static const int16_t sin_tab[66] = {
        0,   804,  1608,  2410,  3212,  4011,  4808,  5602,
     6393,  7179,  7962,  8739,  9512, 10278, 11039, 11793,
    12539, 13279, 14010, 14732, 15446, 16151, 16846, 17530,
    18204, 18868, 19519, 20159, 20787, 21403, 22005, 22594,
    23170, 23731, 24279, 24811, 25329, 25832, 26319, 26790,
    27245, 27683, 28105, 28510, 28898, 29268, 29621, 29956,
    30273, 30571, 30852, 31113, 31356, 31580, 31785, 31971,
    32137, 32285, 32412, 32521, 32609, 32678, 32728, 32757,
    32767,
    32767,      /* padding: only read as the far end of the last interval */
};

/* --------------------------------------------------------------------------
 *  Map.  0 = empty, 1..8 = wall tile ids.  The outer ring is solid, so a ray
 *  can never leave the map; the DDA also treats anything outside as solid.
 *
 *      0 1 2 3 4 5 6 7 8 9 a b c d e f
 *   0  1 1 1 1 1 1 1 1 1 1 1 1 1 1 1 1
 *   1  1 . . . . . 1 . . . . 2 2 2 2 1
 *   2  1 . 3 3 . . 1 . . . . . . . 2 1
 *   3  1 . 3 . . . . . 4 4 . . . . 2 1   <- spawn (3.5, 3.5) facing +x
 *   4  1 . . . . . 1 . 4 . . . . . . 1
 *   5  1 1 . 1 1 . 1 . . . 5 5 . . . 1
 *   6  1 . . . 1 . . . . . 5 . . 6 . 1
 *   7  1 . 7 . . . . . 1 1 . . . 6 . 1
 *   8  1 . 7 . . . . . 1 . . . . . . 1
 *   9  1 . . . 8 8 . . 1 . . 1 1 1 . 1
 *  10  1 . . . . . . . . . . . . 1 . 1
 *  11  1 1 1 . . 3 3 . . . . . . 1 . 1
 *  12  1 . . . . 3 . . . 2 2 . . . . 1
 *  13  1 . . 2 . . . . . 2 . . . . . 1
 *  14  1 . . 2 . . . . . . . 4 4 . . 1
 *  15  1 1 1 1 1 1 1 1 1 1 1 1 1 1 1 1
 * ------------------------------------------------------------------------*/
static const uint8_t wolf_cells[RC_MAP_H][RC_MAP_W] = {
    { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 },
    { 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 2, 2, 2, 2, 1 },
    { 1, 0, 3, 3, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 2, 1 },
    { 1, 0, 3, 0, 0, 0, 0, 0, 4, 4, 0, 0, 0, 0, 2, 1 },
    { 1, 0, 0, 0, 0, 0, 1, 0, 4, 0, 0, 0, 0, 0, 0, 1 },
    { 1, 1, 0, 1, 1, 0, 1, 0, 0, 0, 5, 5, 0, 0, 0, 1 },
    { 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 5, 0, 0, 6, 0, 1 },
    { 1, 0, 7, 0, 0, 0, 0, 0, 1, 1, 0, 0, 0, 6, 0, 1 },
    { 1, 0, 7, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 1 },
    { 1, 0, 0, 0, 8, 8, 0, 0, 1, 0, 0, 1, 1, 1, 0, 1 },
    { 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 1 },
    { 1, 1, 1, 0, 0, 3, 3, 0, 0, 0, 0, 0, 0, 1, 0, 1 },
    { 1, 0, 0, 0, 0, 3, 0, 0, 0, 2, 2, 0, 0, 0, 0, 1 },
    { 1, 0, 0, 2, 0, 0, 0, 0, 0, 2, 0, 0, 0, 0, 0, 1 },
    { 1, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 4, 4, 0, 0, 1 },
    { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 },
};

static const uint8_t *const wolf_rows[RC_MAP_H] = {
    wolf_cells[0],  wolf_cells[1],  wolf_cells[2],  wolf_cells[3],
    wolf_cells[4],  wolf_cells[5],  wolf_cells[6],  wolf_cells[7],
    wolf_cells[8],  wolf_cells[9],  wolf_cells[10], wolf_cells[11],
    wolf_cells[12], wolf_cells[13], wolf_cells[14], wolf_cells[15],
};

const rc_world_t rc_wolf_world = { wolf_rows, RC_MAP_W, RC_MAP_H };

/* ==========================================================================
 *  Fixed-point primitives
 * ========================================================================*/

/* Unsigned product; callers keep it within 32 bits. */
static uint32_t mul16(uint32_t a, uint32_t b)
{
    return a * b;                       /* one MUL instruction */
}

/* (a * b) >> 15 for a in Q15 and b in Q16.16, result Q16.16. */
static int32_t mul_q15(int32_t a, int32_t b)
{
    uint32_t ua = (a < 0) ? (uint32_t)(-a) : (uint32_t)a;
    uint32_t ub = (b < 0) ? (uint32_t)(-b) : (uint32_t)b;
    int32_t  r  = (int32_t)(mul16(ua, ub) >> 15);

    return ((a < 0) != (b < 0)) ? -r : r;
}

/* 1/x in Q16.16 for x in Q16.16, saturating at 128.0.  Exact (to 1 LSB), which
 * matters for DDA: adjacent x/y crossings can be very close near a corner. */
static uint32_t fix_recip(uint32_t x)
{
    /* 2^32 / x is 1/x in Q16.16; at or below 1/128 cell it saturates. */
    if (x <= 0x200u)
        return 0x00800000u;
    return 0xFFFFFFFFu / x;             /* one DIVU instruction */
}

/* Linear interpolation inside the 65-entry quarter sine table. j is 0..256. */
static int32_t sin_interp(int j)
{
    int     idx = j >> 2;
    int     f   = j & 3;
    int32_t d   = (int32_t)sin_tab[idx + 1] - (int32_t)sin_tab[idx];
    int32_t v   = sin_tab[idx];

    if (f & 1)
        v += d >> 2;
    if (f & 2)
        v += d >> 1;
    return v;
}

/* sin(2*pi*a/1024) in Q15, a in 0..1023. */
static int32_t sin_q15(int a)
{
    int     q = (a >> 8) & 3;
    int     j = a & 255;
    int32_t v;

    if (q & 1)
        j = 256 - j;
    v = sin_interp(j);
    return (q & 2) ? -v : v;
}

/* ==========================================================================
 *  Map queries
 * ========================================================================*/
int rc_cell_at(const rc_world_t *w, int cx, int cy)
{
    if (cx < 0 || cy < 0 || cx >= w->w || cy >= w->h)
        return 1;                               /* outside counts as wall */
    return w->rows[cy][cx];
}

static int blocked(const rc_world_t *w, int32_t x, int32_t y)
{
    int x0 = (x - RC_PLAYER_RADIUS) >> 16;
    int x1 = (x + RC_PLAYER_RADIUS) >> 16;
    int y0 = (y - RC_PLAYER_RADIUS) >> 16;
    int y1 = (y + RC_PLAYER_RADIUS) >> 16;

    return rc_cell_at(w, x0, y0) || rc_cell_at(w, x1, y0) ||
           rc_cell_at(w, x0, y1) || rc_cell_at(w, x1, y1);
}

static void move_step(const rc_world_t *w, rc_camera_t *cam,
                      int32_t fwd, int32_t side)
{
    int32_t dirx = sin_q15((int)cam->angle + 256);    /* Q15 */
    int32_t diry = sin_q15((int)cam->angle);
    int32_t dx   = mul_q15(dirx, fwd) + mul_q15(-diry, side);
    int32_t dy   = mul_q15(diry, fwd) + mul_q15(dirx, side);

    /* One axis at a time, so a blocked axis still allows sliding along it. */
    if (!blocked(w, cam->x + dx, cam->y))
        cam->x += dx;
    if (!blocked(w, cam->x, cam->y + dy))
        cam->y += dy;
}

void rc_move(const rc_world_t *w, rc_camera_t *cam, int32_t fwd, int32_t side)
{
    /* Keep every collision probe shorter than a tile so even a large API call
     * cannot skip over a wall and land in open space on the far side. */
    while (fwd != 0 || side != 0) {
        int32_t sf = (fwd > RC_STEP) ? RC_STEP :
                     (fwd < -RC_STEP) ? -RC_STEP : fwd;
        int32_t ss = (side > RC_STEP) ? RC_STEP :
                     (side < -RC_STEP) ? -RC_STEP : side;

        move_step(w, cam, sf, ss);
        fwd  -= sf;
        side -= ss;
    }
}

/* ==========================================================================
 *  The raycaster
 * ========================================================================*/
void rc_cast(const rc_world_t *w, const rc_camera_t *cam, rc_col_t *cols, int n)
{
    const int32_t px   = cam->x;
    const int32_t py   = cam->y;
    const int     base = (int)cam->angle & (RC_ANGLE_UNITS - 1);
    const int     half = n >> 1;
    int           i;

    for (i = 0; i < n; i++) {
        const int off = i - half;
        const int a   = (base + off) & (RC_ANGLE_UNITS - 1);
        int32_t dirx  = sin_q15(a + 256);         /* Q15 cosine */
        int32_t diry  = sin_q15(a);               /* Q15 sine   */
        int32_t ddx, ddy, sx, sy;
        int     stepx, stepy, mapx, mapy, side = 0, iter = 0;
        uint8_t tile = 0;

        mapx = px >> 16;
        mapy = py >> 16;

        /* ---- deltaDist = 1/|dir| and the distance to the first grid line */
        if (dirx == 0) {
            stepx = 0;
            ddx   = 0;
            sx    = 0x7FFFFFFF;                   /* never taken */
        } else {
            int32_t frac;

            stepx = (dirx > 0) ? 1 : -1;
            frac  = (dirx > 0) ? (RC_ONE - (px & 0xFFFF)) : (px & 0xFFFF);
            ddx   = (int32_t)fix_recip((uint32_t)(dirx < 0 ? -dirx : dirx) << 1);
            sx    = (int32_t)(mul16((uint32_t)frac, (uint32_t)(ddx >> 8)) >> 8);
        }

        if (diry == 0) {
            stepy = 0;
            ddy   = 0;
            sy    = 0x7FFFFFFF;
        } else {
            int32_t frac;

            stepy = (diry > 0) ? 1 : -1;
            frac  = (diry > 0) ? (RC_ONE - (py & 0xFFFF)) : (py & 0xFFFF);
            ddy   = (int32_t)fix_recip((uint32_t)(diry < 0 ? -diry : diry) << 1);
            sy    = (int32_t)(mul16((uint32_t)frac, (uint32_t)(ddy >> 8)) >> 8);
        }

        /* ---- walk the grid until a solid cell is entered ---------------- */
        for (;;) {
            if (++iter > 128)
                break;                            /* cannot happen: map is walled */

            if (sx < sy) {
                sx += ddx;
                mapx += stepx;
                side = 0;
            } else {
                sy += ddy;
                mapy += stepy;
                side = 1;
            }

            if (mapx < 0 || mapx >= w->w || mapy < 0 || mapy >= w->h) {
                tile = 1;                         /* map edge is a solid wall */
                break;
            }
            tile = w->rows[mapy][mapx];
            if (tile)
                break;
        }

        cols[i].tile = tile;
        cols[i].side = (uint8_t)side;

        if (!tile) {
            /* Ray left the map or ran out of steps: leave the floor colour. */
            cols[i].dist = 64 * RC_ONE;
            cols[i].top  = (int16_t)RC_HORIZON;
            cols[i].bot  = (int16_t)RC_HORIZON;
            cols[i].tex_x = 0;
            cols[i].ytop = (int16_t)RC_HORIZON;
            cols[i].h    = 0;
            continue;
        }

        {
            /* Distance travelled along the ray, in cells (Q16.16).  Capped
             * defensively: on a map much larger than this one a long empty
             * run could push t past what the perp multiply can hold. */
            int32_t t = (side ? sy : sx) - (side ? ddy : ddx);

            if (t > 128 * RC_ONE)
                t = 128 * RC_ONE;
            /* cos of this column's offset: turns the Euclidean distance into
             * a perpendicular distance (no fisheye). */
            int32_t corr = sin_q15(off + 256);    /* Q15 */
            int32_t perp = (int32_t)(mul16((uint32_t)(t >> 8),
                                           (uint32_t)corr) >> 7);
            int32_t h    = (int32_t)((fix_recip((uint32_t)perp) *
                                      (uint32_t)RC_WALL_SCALE) >> 16);
            int32_t top, bot;

            if (h < 1)
                h = 1;
            if (h > 8000)
                h = 8000;                         /* fits int16, far off-screen */
            top = RC_HORIZON - (h >> 1);
            bot = top + h - 1;

            /* Texture column: where along the wall face the ray landed
             * (the other coordinate of the hit point), mirrored on two of the
             * four face directions so every face reads left to right. */
            {
                int32_t along = side ? px + (int32_t)(((int64_t)t * dirx) >> 15)
                                     : py + (int32_t)(((int64_t)t * diry) >> 15);
                int     tx    = (int)((along & 0xFFFF) >> 10);

                if ((side == 0 && dirx < 0) || (side == 1 && diry > 0))
                    tx = 63 - tx;
                cols[i].tex_x = (uint8_t)tx;
            }
            cols[i].ytop = (int16_t)top;
            cols[i].h    = (int16_t)h;

            if (top < 0)
                top = 0;
            if (bot > RC_SCREEN_H - 1)
                bot = RC_SCREEN_H - 1;
            if (top > RC_SCREEN_H - 1)
                top = RC_SCREEN_H - 1;
            if (bot < top)
                bot = top;

            cols[i].dist = perp;
            cols[i].top  = (int16_t)top;
            cols[i].bot  = (int16_t)bot;
        }
    }
}

/* ==========================================================================
 *  Helpers exported for the game logic (game.c) and sprites (render.c)
 * ========================================================================*/
uint32_t rc_mul16(uint32_t a, uint32_t b)
{
    return mul16(a, b);
}

/* Signed product (must fit in 32 bits): one MUL instruction.  Done in
 * unsigned arithmetic so the PC build has no signed-overflow UB. */
int32_t rc_imul(int32_t a, int32_t b)
{
    return (int32_t)((uint32_t)a * (uint32_t)b);
}

/* (a * b) >> 16, rounding towards zero (same result as the old shift-add
 * version).  The 64-bit product is MUL + MULH, no library call. */
int32_t rc_mul_fix(int32_t a, int32_t b)
{
    int64_t p = (int64_t)a * b;

    return (int32_t)(p >= 0 ? p >> 16 : -((-p) >> 16));
}

uint32_t rc_recip(uint32_t x)
{
    return fix_recip(x);
}

int32_t rc_sin(int a)
{
    int32_t v = sin_q15(a & (RC_ANGLE_UNITS - 1));

    return v + v;                         /* Q15 -> Q16 */
}

int32_t rc_cos(int a)
{
    int32_t v = sin_q15((a + 256) & (RC_ANGLE_UNITS - 1));

    return v + v;
}

/* atan(i/16) in 1/1024 turn, Q8, i = 0..33 (generated offline:
 * round(atan(i/16) * 1024 / (2*pi) * 256)). */
static const uint16_t atan_tab[34] = {
        0,  2604,  5188,  7733, 10221, 12637, 14968, 17206,
    19344, 21378, 23306, 25128, 26848, 28467, 29991, 31423,
    32768, 34032, 35219, 36335, 37385, 38372, 39302, 40178,
    41004, 41783, 42520, 43217, 43876, 44501, 45094, 45657,
    46192, 46701,
};

int32_t rc_atan_q8(int32_t t)
{
    int      neg = t < 0;
    uint32_t u   = neg ? (uint32_t)0 - (uint32_t)t : (uint32_t)t;
    uint32_t idx, frac;
    int32_t  r;

    if (u > 0x20000u)
        u = 0x20000u;                     /* clamp at |t| = 2 */
    idx  = u >> 12;                       /* 1/16 steps */
    frac = u & 0xFFFu;
    r = (int32_t)atan_tab[idx] +
        (int32_t)(mul16((uint32_t)(atan_tab[idx + 1] - atan_tab[idx]), frac) >> 12);
    return neg ? -r : r;
}

int rc_blocked(const rc_world_t *w, int32_t x, int32_t y, int32_t radius)
{
    int x0 = (x - radius) >> 16;
    int x1 = (x + radius) >> 16;
    int y0 = (y - radius) >> 16;
    int y1 = (y + radius) >> 16;

    return rc_cell_at(w, x0, y0) || rc_cell_at(w, x1, y0) ||
           rc_cell_at(w, x0, y1) || rc_cell_at(w, x1, y1);
}

void rc_slide(const rc_world_t *w, int32_t *x, int32_t *y,
              int32_t dx, int32_t dy, int32_t radius)
{
    const int32_t lim = RC_ONE >> 2;

    while (dx != 0 || dy != 0) {
        int32_t sx = (dx > lim) ? lim : (dx < -lim) ? -lim : dx;
        int32_t sy = (dy > lim) ? lim : (dy < -lim) ? -lim : dy;

        if (!rc_blocked(w, *x + sx, *y, radius))
            *x += sx;
        if (!rc_blocked(w, *x, *y + sy, radius))
            *y += sy;
        dx -= sx;
        dy -= sy;
    }
}

int rc_line_clear(const rc_world_t *w, int32_t x0, int32_t y0,
                  int32_t x1, int32_t y1)
{
    /* 64 samples: a step is at most 1/4 cell for segments up to 16 cells,
     * which covers the whole 16x16 map. */
    int32_t sx = (x1 - x0) >> 6;
    int32_t sy = (y1 - y0) >> 6;
    int32_t x  = x0, y = y0;
    int     k;

    for (k = 1; k < 64; k++) {
        x += sx;
        y += sy;
        if (rc_cell_at(w, x >> 16, y >> 16))
            return 0;
    }
    return 1;
}
