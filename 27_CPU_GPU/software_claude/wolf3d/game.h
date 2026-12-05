/* ===========================================================================
 *  game.h -- wolf3d game rules: player, guards, shooting, pickups
 * ---------------------------------------------------------------------------
 *  No MMIO and no drawing: the same file is compiled for the RV32IM image and
 *  for the host test (host/), which plays the game automatically and renders
 *  screenshots.  render.c reads a game_t and draws it; main.c feeds input.
 *
 *  TIME
 *  ----
 *  The game advances in fixed ticks of 1/60 s.  main.c calls game_tick() as
 *  many times per drawn frame as 1/60 s ticks have passed (input.c works that
 *  out from the controller bridge's time stamps), so the game runs at the same
 *  speed however fast or slow the frames are drawn: a slow frame shows the
 *  world a little further on, it never makes the game run slow or catch up.
 *
 *  UNITS: positions Q16.16 cells (raycast.h), angles 1/1024 turn.
 * ==========================================================================*/
#ifndef GAME_H
#define GAME_H

#include <stdint.h>
#include "raycast.h"

#define G_TICK_HZ        60
#define G_MAX_ENEMIES    10
#define G_MAX_ITEMS      20

/* ---- input for one tick ---------------------------------------------------
 * Axes are -127..127 (already shaped by the bridge: dead zone and curve).
 * fwd > 0 walks forward, strafe > 0 steps right, turn > 0 turns right. */
#define BTN_FIRE   0x01u
#define BTN_RUN    0x02u
#define BTN_START  0x04u

typedef struct {
    int8_t  fwd;
    int8_t  strafe;
    int8_t  turn;
    uint8_t buttons;
} g_input_t;

/* ---- guards ---------------------------------------------------------------*/
enum {
    ES_IDLE,      /* standing, has not seen the player               */
    ES_CHASE,     /* walking towards the player                      */
    ES_AIM,       /* stopped, gun raised: fires when the timer ends  */
    ES_PAIN,      /* just hit, staggered                             */
    ES_DYING,     /* falling over                                    */
    ES_DEAD       /* corpse on the floor                             */
};

#define E_HP          45
#define E_AIM_TICKS   24        /* warning before a guard fires      */
#define E_DIE_TICKS   24
#define E_FLASH_TICKS  6        /* muzzle flash shown on the guard   */

typedef struct {
    int32_t  x, y;              /* Q16.16 cells                       */
    int16_t  hp;
    int16_t  timer;             /* state timer, ticks                 */
    int16_t  cooldown;          /* ticks until it may aim again       */
    uint8_t  state;
    uint8_t  hit_flash;         /* >0: drawn bright (just hit)        */
    uint8_t  fire_flash;        /* >0: drawn with a muzzle flash      */
    uint8_t  sees_player;       /* line of sight, refreshed every few ticks */
    uint8_t  los_timer;
    uint8_t  pad;
} enemy_t;

/* ---- pickups --------------------------------------------------------------*/
enum { IT_NONE, IT_HEALTH, IT_AMMO };

typedef struct {
    int32_t x, y;
    uint8_t type;
    uint8_t pad[3];
} item_t;

/* ---- the whole game -------------------------------------------------------*/
enum { GS_PLAY, GS_DEAD, GS_WON };

#define P_MAX_HEALTH   100
#define P_START_AMMO    24
#define P_MAX_AMMO      99
#define P_FIRE_TICKS    13      /* time between shots while fire is held */
#define P_GUN_TICKS     10      /* recoil animation length               */

typedef struct {
    rc_camera_t cam;            /* position + integer angle for rc_cast  */
    int32_t  angle_q8;          /* angle with 8 fraction bits (smooth turning) */

    int16_t  health;
    int16_t  ammo;
    int32_t  score;
    uint8_t  kills;
    uint8_t  total;             /* guards in the level                   */
    uint8_t  state;             /* GS_*                                  */
    uint8_t  prev_buttons;

    uint16_t state_timer;       /* ticks since entering GS_DEAD / GS_WON */
    uint16_t msg_timer;         /* start-of-level message                */
    uint8_t  fire_cooldown;
    uint8_t  gun_frame;         /* recoil: counts down from P_GUN_TICKS  */
    uint8_t  hurt_timer;        /* red screen edge after being hit       */
    uint8_t  pickup_timer;      /* gold screen edge after a pickup       */
    uint8_t  empty_click;       /* tried to fire with no ammo            */
    uint8_t  moving;
    uint16_t bob_phase;         /* weapon bob, 1/1024 turn               */

    uint32_t rng;
    uint32_t ticks;
    uint8_t  god;               /* host test only: guards cannot hurt    */

    uint8_t  n_enemies;
    uint8_t  n_items;
    enemy_t  enemies[G_MAX_ENEMIES];
    item_t   items[G_MAX_ITEMS];
} game_t;

extern const rc_world_t *const g_world;

void game_reset(game_t *g);
void game_tick(game_t *g, const g_input_t *in);

/* Distance approximation (max + 3/8 min), Q16.16, error under 7%. */
int32_t g_approx_dist(int32_t dx, int32_t dy);

#endif /* GAME_H */
