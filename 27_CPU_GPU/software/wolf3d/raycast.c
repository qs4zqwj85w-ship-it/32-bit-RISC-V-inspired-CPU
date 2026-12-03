/* ===========================================================================
 *  raycast.c -- bounded-map DDA raycaster, integer only, no MMIO
 * ---------------------------------------------------------------------------
 *  Compiled unchanged for the RV32I image and for the host test.  Its own
 *  independent implementation: no code or data from id-Software/wolf3d or from
 *  sysprog21/raycaster.
 *
 *  WHY THERE IS NO '*', '/' OR '%'
 *  -------------------------------
 *  The image is -march=rv32i_zicsr and linked -nostdlib, so `a * b` would
 *  become a call to __mulsi3 and `a / b` a call to __udivsi3, neither of which
 *  exists in the image (build.sh fails on undefined symbols).  Everything here
 *  is therefore shifts, adds, comparisons and small tables:
 *
 *    - sin/cos: 65-entry quarter-wave Q15 table + linear interpolation
 *      (max error ~2 LSB of 32767, i.e. 6e-5),
 *    - 1/x: 256-entry Q16.16 reciprocal table over [1,2), with linear
 *      interpolation between midpoint samples and exact endpoints;
 *    - scaling of two 16-bit quantities: mul16(), a 16-step shift-add.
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
 *      recip_tab[k] = round(65536 * 65536 / (65536 + 256*k + 128))    k=0..255
 *  i.e. a quarter sine wave in Q15 and 1/x in Q16.16 for x in [1,2) sampled
 *  at the midpoint of each of 256 buckets.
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

static const uint32_t recip_tab[256] = {
    65408, 65154, 64902, 64652, 64404, 64158, 63913, 63671,
    63430, 63191, 62954, 62719, 62485, 62253, 62023, 61795,
    61568, 61343, 61119, 60897, 60677, 60458, 60241, 60026,
    59812, 59599, 59388, 59179, 58971, 58764, 58559, 58356,
    58153, 57952, 57753, 57555, 57358, 57163, 56968, 56776,
    56584, 56394, 56205, 56017, 55831, 55646, 55462, 55279,
    55098, 54917, 54738, 54560, 54383, 54207, 54033, 53859,
    53687, 53516, 53346, 53177, 53009, 52842, 52676, 52511,
    52347, 52184, 52022, 51862, 51702, 51543, 51385, 51228,
    51072, 50917, 50763, 50610, 50458, 50306, 50156, 50007,
    49858, 49710, 49563, 49417, 49272, 49128, 48985, 48842,
    48700, 48559, 48419, 48280, 48141, 48003, 47867, 47730,
    47595, 47460, 47326, 47193, 47061, 46929, 46798, 46668,
    46539, 46410, 46282, 46155, 46028, 45902, 45777, 45652,
    45528, 45405, 45283, 45161, 45040, 44919, 44799, 44680,
    44561, 44443, 44326, 44209, 44093, 43977, 43862, 43748,
    43634, 43521, 43408, 43296, 43185, 43074, 42963, 42854,
    42744, 42636, 42528, 42420, 42313, 42207, 42101, 41996,
    41891, 41786, 41683, 41579, 41476, 41374, 41272, 41171,
    41070, 40970, 40870, 40771, 40672, 40574, 40476, 40378,
    40281, 40185, 40089, 39993, 39898, 39804, 39709, 39616,
    39522, 39429, 39337, 39245, 39153, 39062, 38971, 38881,
    38791, 38702, 38613, 38524, 38436, 38348, 38260, 38173,
    38087, 38000, 37915, 37829, 37744, 37659, 37575, 37491,
    37407, 37324, 37241, 37159, 37077, 36995, 36914, 36833,
    36752, 36672, 36592, 36512, 36433, 36354, 36275, 36197,
    36119, 36041, 35964, 35887, 35810, 35734, 35658, 35583,
    35507, 35432, 35358, 35283, 35209, 35136, 35062, 34989,
    34916, 34844, 34771, 34700, 34628, 34557, 34486, 34415,
    34344, 34274, 34204, 34135, 34065, 33996, 33928, 33859,
    33791, 33723, 33655, 33588, 33521, 33454, 33387, 33321,
    33255, 33189, 33124, 33059, 32994, 32929, 32864, 32800,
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

/* Exact 16x16 -> 32 bit unsigned multiply as 16 shift-adds.  Both arguments
 * must be <= 0xFFFF except that a 17th bit in `b` is harmless as long as the
 * true product still fits in 32 bits (see the frac == 65536 case below). */
static uint32_t mul16(uint32_t a, uint32_t b)
{
    uint32_t r = 0;

    while (b) {
        if (b & 1u)
            r += a;
        a <<= 1;
        b >>= 1;
    }
    return r;
}

/* (a * b) >> 15 for a in Q15 and b in Q16.16, result Q16.16. */
static int32_t mul_q15(int32_t a, int32_t b)
{
    uint32_t ua = (a < 0) ? (uint32_t)(-a) : (uint32_t)a;
    uint32_t ub = (b < 0) ? (uint32_t)(-b) : (uint32_t)b;
    int32_t  r  = (int32_t)(mul16(ua, ub) >> 15);

    return ((a < 0) != (b < 0)) ? -r : r;
}

/* 1/x in Q16.16 for x in Q16.16, saturating at 128.0.  Normalise x into
 * [1,2), interpolate between the 256 midpoint samples (using exact endpoints
 * at 1.0 and 2.0), then undo the exponent shift.  Interpolation matters for
 * DDA: adjacent x/y crossings can differ by less than the old 0.2% table-bin
 * error, which is enough to select the wrong wall near a corner. */
static uint32_t fix_recip(uint32_t x)
{
    int      s = 0;
    uint32_t r;
    uint32_t v;
    uint32_t frac;
    uint32_t idx;
    uint32_t rem;

    if (x == 0u)
        return 0x00800000u;                     /* +inf, clamped to 128.0 */

    while (x >= 0x20000u) { x >>= 1; s++; }      /* x < 2.0 */
    while (x <  0x10000u) { x <<= 1; s--; }      /* x >= 1.0 */

    frac = x - 0x10000u;
    if (frac < 128u) {
        /* Exact reciprocal at 1.0, interpolating to the first midpoint. */
        r = 0x10000u -
            (mul16(0x10000u - recip_tab[0], frac) >> 7);
    } else {
        uint32_t u = frac - 128u;
        uint32_t r0, r1;

        idx = u >> 8;
        rem = u & 0xFFu;
        r0 = recip_tab[idx];
        r1 = (idx == 255u) ? 0x8000u : recip_tab[idx + 1u];
        r  = r0 - (mul16(r0 - r1, rem) >> 8);
    }

    if (s >= 0)
        return (s >= 32) ? 0u : (r >> s);

    if (-s > 8)
        return 0x00800000u;
    v = r << (-s);
    return (v > 0x00800000u) ? 0x00800000u : v;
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
            top = RC_HORIZON - (h >> 1);
            bot = top + h - 1;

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
