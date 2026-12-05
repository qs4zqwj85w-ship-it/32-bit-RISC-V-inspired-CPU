/* ===========================================================================
 *  game.h -- ISO SIEGE: an isometric twin-stick arena shooter (game rules)
 * ---------------------------------------------------------------------------
 *  No MMIO and no drawing, so the same code runs on the board and in the PC
 *  test (host/).  The game advances in fixed 1/60 s ticks; main.c runs as many
 *  ticks per frame as really passed (see input.h), so speed does not depend
 *  on the frame rate.
 *
 *  WORLD: a MAP_W x MAP_H tile grid; positions are Q16.16 tiles, tile (tx, ty)
 *  covers [tx, tx+1) x [ty, ty+1).  The isometric view (render.c) draws +x
 *  down-right and +y down-left on screen.
 *
 *  Built -march=rv32im: '*' and '/' are hardware instructions on this CPU.
 * ==========================================================================*/
#ifndef GAME_H
#define GAME_H

#include <stdint.h>

#define FX_ONE        0x10000
#define FX(v)         ((int32_t)((v) * 65536.0))      /* constants only */
#define TICK_HZ       60

#define MAP_W         24
#define MAP_H         24

#define MAX_ENEMIES   24
#define MAX_BULLETS   56
#define MAX_PARTICLES 72
#define MAX_PICKUPS   8

/* tiles */
enum { T_FLOOR, T_WALL, T_CRATE, T_PAD };

/* ---- input for one tick ---------------------------------------------------
 * Sticks in SCREEN directions, -127..127 (x right, y down): pushing a stick
 * up moves/aims up the screen whatever the isometric angle. */
#define BTN_FIRE   0x01u
#define BTN_DASH   0x02u
#define BTN_START  0x04u

typedef struct {
    int8_t  mx, my;            /* move stick  */
    int8_t  ax, ay;            /* aim stick: firing while pushed past half way */
    uint8_t buttons;
} g_input_t;

/* ---- things in the world ------------------------------------------------ */
enum { EN_NONE, EN_DRONE, EN_GUNNER };

typedef struct {
    int32_t x, y;
    int16_t hp;
    int16_t cooldown;          /* until it may attack again   */
    int16_t timer;             /* behaviour timer             */
    uint8_t type;
    uint8_t flash;             /* >0: just hit                */
    int8_t  strafe;            /* gunner: +1 / -1             */
    uint8_t spawn;             /* >0: materialising, harmless */
    uint8_t pad[2];
} enemy_t;

typedef struct {
    int32_t x, y, vx, vy;      /* Q16.16 tiles and tiles/tick */
    int16_t life;              /* ticks left, 0 = free slot   */
    uint8_t hostile;           /* 1 = fired by an enemy       */
    uint8_t pad;
} bullet_t;

typedef struct {
    int32_t x, y, vx, vy;
    int16_t z, vz;             /* height in pixels, Q4 / per tick */
    uint8_t life, color;       /* color: index into render palette */
} particle_t;

typedef struct {
    int32_t x, y;
    int16_t life;              /* 0 = free */
    uint8_t pad[2];
} pickup_t;

enum { GS_PLAY, GS_OVER };

#define P_MAX_HP      100
#define P_FIRE_TICKS  7
#define P_DASH_TICKS  9
#define P_DASH_COOL   50

typedef struct {
    /* player */
    int32_t  px, py;
    int32_t  aim_x, aim_y;     /* unit aim vector, Q16.16 world   */
    int16_t  hp;
    uint8_t  fire_cool, gun_frame;
    uint8_t  dash_t, dash_cool, hurt, moving;
    uint16_t walk_phase;

    /* camera (screen offset of world origin), follows the player smoothly */
    int32_t  cam_sx, cam_sy;   /* Q16.16 pixels */

    /* flow */
    uint8_t  state, prev_buttons;
    uint16_t wave;
    uint16_t to_spawn;         /* enemies of this wave still to appear */
    uint16_t spawn_timer;
    uint16_t wave_break;       /* ticks of calm before the next wave */
    uint16_t msg_timer;
    uint16_t over_timer;
    int32_t  score;
    uint32_t kills;
    uint32_t ticks;
    uint32_t rng;
    uint8_t  god;              /* host test only */

    enemy_t    enemies[MAX_ENEMIES];
    bullet_t   bullets[MAX_BULLETS];
    particle_t parts[MAX_PARTICLES];
    pickup_t   pickups[MAX_PICKUPS];
} game_t;

extern const char *const g_map[MAP_H];

int      g_tile(int tx, int ty);                       /* T_*, outside = wall */
int      g_solid(int tx, int ty);                      /* wall or crate */
int      g_blocked(int32_t x, int32_t y, int32_t r);   /* circle-ish box vs tiles */
int      g_line_clear(int32_t x0, int32_t y0, int32_t x1, int32_t y1);
int32_t  g_dist(int32_t dx, int32_t dy);               /* approx length, Q16.16 */
int      g_alive_enemies(const game_t *g);

void game_reset(game_t *g);
void game_tick(game_t *g, const g_input_t *in);

#endif /* GAME_H */
