/* ===========================================================================
 *  raycast.h -- bounded-map DDA raycaster core for the wolf3d demo
 * ---------------------------------------------------------------------------
 *  Deliberately free of MMIO: nothing here includes gpu.h or touches a
 *  register, so exactly the same object file is compiled for the RV32I image
 *  and for the host test (test_raycast.c).  The renderer turns an rc_col_t per
 *  screen column into GPU FILL_RECT commands; it never knows which world cell
 *  or distance produced them.
 *
 *  UNITS
 *  -----
 *  World coordinates are Q16.16 cells: one map cell is 65536.  Positions are
 *  cell-corner based, so (2.5, 3.5) is the centre of cell (2, 3).
 *  Angles are 1/1024 of a turn; angle 0 points +x (east) and angle grows
 *  towards +y (south, i.e. down on screen), so dir = (cos a, sin a).
 *
 *  PROJECTION (the constants the host test re-derives independently)
 *  ----------------------------------------------------------------
 *  Rays are cast one angle unit apart, column i at (heading + i - n/2), i.e.
 *  an equiangular (not screen-linear) sweep of n angle units.  With
 *  RC_COLS = 160 that is a 160/1024 turn = 56.25 deg horizontal field.
 *  Equiangular rays alone give a fisheye, so the Euclidean hit distance is
 *  multiplied by cos(i - n/2) to get the perpendicular distance; wall height
 *  is then RC_WALL_SCALE / perpendicular_distance, centred on RC_HORIZON.
 * ==========================================================================*/
#ifndef RAYCAST_H
#define RAYCAST_H

#include <stdint.h>

/* ---- screen geometry (320x240 RGB565, two pixels per ray) --------------- */
#define RC_SCREEN_W      320
#define RC_SCREEN_H      240
#define RC_COL_W           2                       /* pixels per column    */
#define RC_COLS          (RC_SCREEN_W / RC_COL_W)  /* 160 rays             */

/* The 160 two-pixel columns must tile the 320-pixel scanout exactly, with no
 * gap and no overlap, or the right edge would be stale/undrawn. */
#if RC_COLS * RC_COL_W != RC_SCREEN_W
#error "RC_COL_W must divide RC_SCREEN_W exactly"
#endif

/* ---- projection constants ----------------------------------------------
 * One ray per angle unit and RC_COL_W pixels per ray gives
 *   RC_COL_W / (2*pi/RC_ANGLE_UNITS) = 2 / 0.006136 = 326 pixels per radian
 * across the picture.  A 1-cell-tall wall at perpendicular distance d must
 * project to about 326/d pixels for a face to come out square rather than
 * squat, so RC_WALL_SCALE sits at that scale (300 rather than 326 because the
 * equiangular sweep compresses the edges, and the average is what the eye
 * uses). */
#define RC_HORIZON       120                       /* eye level scanline   */
#define RC_WALL_SCALE    300                       /* pixels at 1 cell away */
#define RC_ANGLE_UNITS  1024                       /* angle units per turn */

/* ---- one map cell is 65536 in Q16.16 world units ----------------------- */
#define RC_ONE           0x10000

/* ---- demo map size ----------------------------------------------------- */
#define RC_MAP_W           16
#define RC_MAP_H           16

/* ---- player ------------------------------------------------------------ */
#define RC_PLAYER_RADIUS 0x2000    /* 0.125 cell: keeps the camera off walls */
#define RC_STEP          0x1200    /* 0.0703 cell per forward/strafe press   */
#define RC_TURN_STEP     10        /* 3.5 deg per turn press                 */

/* A map: `rows[y]` points at w bytes, non-zero = solid wall (1..8 = tile id).
 * Row pointers instead of rows[y * w + x] so indexing needs no multiplication
 * (RV32I has no multiply instruction). */
typedef struct {
    const uint8_t *const *rows;
    int                   w;
    int                   h;
} rc_world_t;

typedef struct {
    int32_t  x, y;      /* Q16.16 world position, cell corner based        */
    uint16_t angle;     /* 1/1024 turn, 0 = +x                             */
} rc_camera_t;

/* One screen column.  Drawing contract (see main.c): the wall occupies the
 * inclusive band top..bot of this column's RC_COL_W pixels, ceiling fills
 * above it and floor below it, so a column pair is fully covered whatever the
 * wall height is. */
typedef struct {
    int16_t top;        /* first wall scanline, inclusive                  */
    int16_t bot;        /* last wall scanline, inclusive                   */
    int32_t dist;       /* perpendicular distance, Q16.16 cells            */
    uint8_t tile;       /* wall tile id, 0 if the ray hit nothing          */
    uint8_t side;       /* 0 = x face (step in x), 1 = y face              */
    uint8_t tex_x;      /* where along the wall face the ray hit, 0..63    */
    int16_t ytop;       /* wall top before clipping (may be < 0)           */
    int16_t h;          /* wall height in pixels before clipping           */
} rc_col_t;

/* The demo map (16x16, walled in on all four sides) and its descriptor. */
extern const rc_world_t rc_wolf_world;

/* Cast `n` columns for `cam` into `cols` (n <= RC_COLS).  Never reads outside
 * the map: out-of-bounds cells count as solid, and the traversal is capped. */
void rc_cast(const rc_world_t *w, const rc_camera_t *cam, rc_col_t *cols, int n);

/* Tile id at cell (cx, cy); 0 for empty, 1..8 for walls, and 1 for anything
 * outside the map (a solid boundary). */
int rc_cell_at(const rc_world_t *w, int cx, int cy);

/* Move `fwd` along the view direction and `side` along the right vector (both
 * Q16.16 cells). Large requests are subdivided into steps no longer than
 * RC_STEP, and each step checks the player-radius footprint to prevent
 * tunnelling through walls while preserving wall sliding. `angle` is unchanged. */
void rc_move(const rc_world_t *w, rc_camera_t *cam, int32_t fwd, int32_t side);

/* ---- helpers shared with the game logic and the sprite renderer ----------
 * Same rule as the rest of this file: no '*', '/' or '%' on run-time values,
 * because the RV32I image has no multiply/divide instructions and no libgcc. */
uint32_t rc_mul16(uint32_t a, uint32_t b);      /* a, b <= 0xFFFF, exact       */
int32_t  rc_imul(int32_t a, int32_t b);         /* a*b, result must fit 32 bits */
int32_t  rc_mul_fix(int32_t a, int32_t b);      /* (a*b) >> 16, Q16.16 product */
uint32_t rc_recip(uint32_t x);                  /* 1/x Q16.16, capped at 128.0  */
int32_t  rc_sin(int a);                         /* sin, a in 1/1024 turn, Q16  */
int32_t  rc_cos(int a);                         /* cos, a in 1/1024 turn, Q16  */
int32_t  rc_atan_q8(int32_t t);                 /* atan(t) for t Q16.16 in
                                                 * [-2, 2], in 1/1024 turn, Q8 */

/* Is a square of half-size `radius` centred on (x, y) touching a wall? */
int  rc_blocked(const rc_world_t *w, int32_t x, int32_t y, int32_t radius);

/* Move (x, y) by (dx, dy), one axis at a time so a wall in one direction
 * still lets the body slide along it.  Steps are split to < 1/4 cell. */
void rc_slide(const rc_world_t *w, int32_t *x, int32_t *y,
              int32_t dx, int32_t dy, int32_t radius);

/* 1 if the straight segment between two points crosses no wall cell
 * (sampled every <= 1/4 cell over up to 16 cells), else 0. */
int  rc_line_clear(const rc_world_t *w, int32_t x0, int32_t y0,
                   int32_t x1, int32_t y1);

#endif /* RAYCAST_H */
