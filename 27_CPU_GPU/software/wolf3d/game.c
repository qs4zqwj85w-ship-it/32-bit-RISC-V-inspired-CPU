/* ===========================================================================
 *  game.c -- wolf3d game rules (see game.h).  Integer only (products via
 *  rc_imul / rc_mul_fix, which are single MUL instructions on the board).
 * ==========================================================================*/
#include "game.h"

const rc_world_t *const g_world = &rc_wolf_world;

/* ---- tuning (per 1/60 s tick unless stated) ------------------------------ */
#define P_WALK          0x0E00     /* 0.055 cell: 3.3 cells/s at full stick */
#define P_RUN           0x1500     /* 0.082 cell: 4.9 cells/s               */
#define P_TURN_Q8       2304       /* 9 angle units: 190 deg/s at full stick */
#define P_BODY          0x6000     /* closest the player gets to a guard    */
#define E_SPEED         0x0480     /* 1.1 cells/s                           */
#define E_RADIUS        0x3000
#define E_STOP_DIST     0x16000    /* guards stop 1.4 cells away            */
#define E_SIGHT         (12 * RC_ONE)
#define E_RANGE         (10 * RC_ONE)
#define E_HEAR_DIST     (5 * RC_ONE)
#define ITEM_REACH      0x8000     /* half a cell                           */


/* Guard and pickup placement: open cells of the raycast.c map (the host test
 * checks that every one of them really is open). */
static const uint8_t guard_cells[][2] = {
    { 9, 2 }, { 13, 4 }, { 12, 7 }, { 7, 8 },
    { 14, 10 }, { 3, 12 }, { 10, 13 }, { 14, 14 },
};
#define N_GUARDS (int)(sizeof guard_cells / sizeof guard_cells[0])

static const uint8_t item_cells[][3] = {
    { 10, 1, IT_HEALTH }, { 5, 6, IT_AMMO }, { 1, 13, IT_HEALTH },
    { 12, 10, IT_AMMO }, { 1, 8, IT_AMMO }, { 7, 14, IT_HEALTH },
};
#define N_START_ITEMS (int)(sizeof item_cells / sizeof item_cells[0])

/* ---- helpers --------------------------------------------------------------*/
static uint32_t rnd(game_t *g)
{
    uint32_t x = g->rng;

    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    g->rng = x;
    return x;
}

static int32_t iabs(int32_t v) { return v < 0 ? -v : v; }

int32_t g_approx_dist(int32_t dx, int32_t dy)
{
    int32_t a = iabs(dx), b = iabs(dy);

    if (a < b) { int32_t t = a; a = b; b = t; }
    return a + (b >> 2) + (b >> 3);
}

static void add_item(game_t *g, int32_t x, int32_t y, uint8_t type)
{
    item_t *it = g->items;
    int     i;

    for (i = 0; i < g->n_items; i++, it++)
        if (it->type == IT_NONE)
            break;                          /* reuse a collected slot */
    if (i == g->n_items) {
        if (g->n_items >= G_MAX_ITEMS)
            return;
        g->n_items++;
    }
    it->x = x;
    it->y = y;
    it->type = type;
}

void game_reset(game_t *g)
{
    uint32_t seed = g->rng ? g->rng : 0x2545F491u;
    uint8_t  god  = g->god;
    uint8_t *p    = (uint8_t *)g;
    uint32_t i;
    enemy_t *e;

    for (i = 0; i < sizeof *g; i++)
        p[i] = 0;

    g->rng      = seed;
    g->god      = god;
    g->cam.x    = 3 * RC_ONE + RC_ONE / 2;     /* spawn: centre of (3, 3) */
    g->cam.y    = 3 * RC_ONE + RC_ONE / 2;
    g->angle_q8 = 0;
    g->cam.angle = 0;
    g->health   = P_MAX_HEALTH;
    g->ammo     = P_START_AMMO;
    g->state    = GS_PLAY;
    g->msg_timer = 3 * G_TICK_HZ;
    g->prev_buttons = 0xFF;                    /* a held button must be released first */

    e = g->enemies;
    for (i = 0; i < (uint32_t)N_GUARDS; i++, e++) {
        e->x  = (int32_t)guard_cells[i][0] * RC_ONE + RC_ONE / 2;
        e->y  = (int32_t)guard_cells[i][1] * RC_ONE + RC_ONE / 2;
        e->hp = E_HP;
        e->state = ES_IDLE;
        e->los_timer = (uint8_t)(1 + (i & 7));  /* stagger the sight checks */
    }
    g->n_enemies = (uint8_t)N_GUARDS;
    g->total     = (uint8_t)N_GUARDS;

    for (i = 0; i < (uint32_t)N_START_ITEMS; i++)
        add_item(g, (int32_t)item_cells[i][0] * RC_ONE + RC_ONE / 2,
                    (int32_t)item_cells[i][1] * RC_ONE + RC_ONE / 2,
                    item_cells[i][2]);
}

/* Is (x, y) inside a living guard's body? */
static int hits_guard(const game_t *g, int32_t x, int32_t y)
{
    const enemy_t *e = g->enemies;
    int i;

    for (i = 0; i < g->n_enemies; i++, e++) {
        if (e->state >= ES_DYING)
            continue;
        if (iabs(e->x - x) < P_BODY && iabs(e->y - y) < P_BODY)
            return 1;
    }
    return 0;
}

/* ---- player ---------------------------------------------------------------*/
static void move_player(game_t *g, const g_input_t *in)
{
    int32_t speed = (in->buttons & BTN_RUN) ? P_RUN : P_WALK;
    int32_t fwd   = rc_imul(in->fwd, speed) >> 7;
    int32_t side  = rc_imul(in->strafe, speed) >> 7;
    int     a;
    int32_t c, s, dx, dy, nx, ny;

    g->angle_q8 += rc_imul(in->turn, P_TURN_Q8) >> 7;
    g->angle_q8 &= (RC_ANGLE_UNITS << 8) - 1;
    g->cam.angle = (uint16_t)(g->angle_q8 >> 8);

    g->moving = (fwd != 0 || side != 0);
    if (!g->moving)
        return;
    g->bob_phase = (uint16_t)((g->bob_phase + ((in->buttons & BTN_RUN) ? 28 : 20)) &
                              (RC_ANGLE_UNITS - 1));

    a  = g->cam.angle;
    c  = rc_cos(a);
    s  = rc_sin(a);
    dx = rc_mul_fix(c, fwd) - rc_mul_fix(s, side);
    dy = rc_mul_fix(s, fwd) + rc_mul_fix(c, side);

    /* Walls first (sliding), then guards block like solid pillars. */
    nx = g->cam.x;
    ny = g->cam.y;
    rc_slide(g_world, &nx, &ny, dx, dy, RC_PLAYER_RADIUS);
    if (!hits_guard(g, nx, g->cam.y))
        g->cam.x = nx;
    if (!hits_guard(g, g->cam.x, ny))
        g->cam.y = ny;
}

static void alert_guards(game_t *g)
{
    enemy_t *e = g->enemies;
    int i;

    for (i = 0; i < g->n_enemies; i++, e++) {
        int32_t d;

        if (e->state != ES_IDLE)
            continue;
        d = g_approx_dist(g->cam.x - e->x, g->cam.y - e->y);
        if (d < E_HEAR_DIST || (e->sees_player && d < E_SIGHT)) {
            e->state    = ES_CHASE;
            e->cooldown = (int16_t)(20 + (rnd(g) & 31));
        }
    }
}

/* Hitscan along the view direction: the nearest living guard whose body
 * straddles the centre line and that no wall hides. */
static void fire(game_t *g)
{
    int32_t  c = rc_cos(g->cam.angle), s = rc_sin(g->cam.angle);
    enemy_t *best = 0;
    int32_t  best_depth = 0x7FFFFFFF;
    enemy_t *e = g->enemies;
    int      i;

    g->ammo--;
    g->fire_cooldown = P_FIRE_TICKS;
    g->gun_frame     = P_GUN_TICKS;

    for (i = 0; i < g->n_enemies; i++, e++) {
        int32_t rx, ry, depth, lat;

        if (e->state >= ES_DYING)
            continue;
        rx = e->x - g->cam.x;
        ry = e->y - g->cam.y;
        depth = rc_mul_fix(rx, c) + rc_mul_fix(ry, s);
        if (depth < 0x2000 || depth >= best_depth)
            continue;
        lat = rc_mul_fix(ry, c) - rc_mul_fix(rx, s);
        if (iabs(lat) > 0x4C00 + (depth >> 5))
            continue;
        if (!rc_line_clear(g_world, g->cam.x, g->cam.y, e->x, e->y))
            continue;
        best = e;
        best_depth = depth;
    }

    if (best) {
        best->hp -= (int16_t)(14 + (rnd(g) & 15));
        best->hit_flash = 6;
        if (best->hp <= 0) {
            best->state = ES_DYING;
            best->timer = E_DIE_TICKS;
            best->fire_flash = 0;
            g->kills++;
            g->score += 100;
            add_item(g, best->x, best->y, IT_AMMO);   /* dropped clip */
        } else {
            best->state = ES_PAIN;
            best->timer = 10;
        }
    }
    alert_guards(g);
}

static void pick_up(game_t *g)
{
    item_t *it = g->items;
    int i;

    for (i = 0; i < g->n_items; i++, it++) {
        if (it->type == IT_NONE)
            continue;
        if (iabs(it->x - g->cam.x) > ITEM_REACH || iabs(it->y - g->cam.y) > ITEM_REACH)
            continue;
        if (it->type == IT_HEALTH) {
            if (g->health >= P_MAX_HEALTH)
                continue;                       /* leave it for later */
            g->health += 25;
            if (g->health > P_MAX_HEALTH)
                g->health = P_MAX_HEALTH;
        } else {
            if (g->ammo >= P_MAX_AMMO)
                continue;
            g->ammo += 12;
            if (g->ammo > P_MAX_AMMO)
                g->ammo = P_MAX_AMMO;
        }
        it->type = IT_NONE;
        g->pickup_timer = 12;
        g->score += 10;
    }
}

/* ---- guards ---------------------------------------------------------------*/
static void guard_shoots(game_t *g, enemy_t *e, int32_t dist)
{
    int32_t p = 210 - (dist >> 12);             /* 16 less per cell of distance */

    if (g->moving)
        p -= 30;
    if (p < 40)
        p = 40;
    e->fire_flash = E_FLASH_TICKS;
    if ((int32_t)(rnd(g) & 255u) < p && !g->god) {
        int dmg = 4 + (int)(rnd(g) & 7u) + (dist < 3 * RC_ONE ? 5 : 0);

        g->health -= (int16_t)dmg;
        g->hurt_timer = 14;
        if (g->health <= 0) {
            g->health = 0;
            g->state = GS_DEAD;
            g->state_timer = 0;
        }
    }
}

static void guard_tick(game_t *g, enemy_t *e)
{
    int32_t dx, dy, dist;

    if (e->state == ES_DEAD)
        return;
    if (e->hit_flash)
        e->hit_flash--;
    if (e->fire_flash)
        e->fire_flash--;
    if (e->state == ES_DYING) {
        if (--e->timer <= 0)
            e->state = ES_DEAD;
        return;
    }

    dx   = g->cam.x - e->x;
    dy   = g->cam.y - e->y;
    dist = g_approx_dist(dx, dy);

    if (--e->los_timer == 0) {
        e->los_timer   = 8;
        e->sees_player = dist < E_SIGHT &&
                         rc_line_clear(g_world, e->x, e->y, g->cam.x, g->cam.y);
    }

    switch (e->state) {
    case ES_IDLE:
        if (e->sees_player) {
            e->state    = ES_CHASE;
            e->cooldown = (int16_t)(30 + (rnd(g) & 31));   /* reaction time */
        }
        break;

    case ES_PAIN:
        if (--e->timer <= 0)
            e->state = ES_CHASE;
        break;

    case ES_CHASE:
        if (dist > E_STOP_DIST && dist > 0) {
            /* unit vector towards the player: d / |d| */
            int32_t inv = (int32_t)rc_recip((uint32_t)dist);
            int32_t ux  = rc_mul_fix(dx, inv);
            int32_t uy  = rc_mul_fix(dy, inv);
            int32_t nx  = e->x, ny = e->y;

            rc_slide(g_world, &nx, &ny, rc_mul_fix(ux, E_SPEED),
                     rc_mul_fix(uy, E_SPEED), E_RADIUS);
            /* do not walk into the player */
            if (g_approx_dist(g->cam.x - nx, g->cam.y - ny) > P_BODY + 0x2000) {
                e->x = nx;
                e->y = ny;
            }
        }
        if (e->cooldown > 0)
            e->cooldown--;
        else if (e->sees_player && dist < E_RANGE) {
            e->state = ES_AIM;
            e->timer = E_AIM_TICKS;
        }
        break;

    case ES_AIM:
        if (!e->sees_player) {
            e->state = ES_CHASE;
            break;
        }
        if (--e->timer <= 0) {
            guard_shoots(g, e, dist);
            e->state    = ES_CHASE;
            e->cooldown = (int16_t)(45 + (rnd(g) & 63));
        }
        break;

    default:
        break;
    }
}

/* ---- one tick -------------------------------------------------------------*/
void game_tick(game_t *g, const g_input_t *in)
{
    uint8_t pressed = (uint8_t)(in->buttons & (uint8_t)~g->prev_buttons);
    enemy_t *e;
    int i;

    g->prev_buttons = in->buttons;
    g->ticks++;
    if (g->gun_frame)    g->gun_frame--;
    if (g->hurt_timer)   g->hurt_timer--;
    if (g->pickup_timer) g->pickup_timer--;
    if (g->empty_click)  g->empty_click--;
    if (g->msg_timer)    g->msg_timer--;

    /* guards keep falling over even after the level ends */
    e = g->enemies;
    if (g->state != GS_PLAY) {
        for (i = 0; i < g->n_enemies; i++, e++)
            if (e->state == ES_DYING && --e->timer <= 0)
                e->state = ES_DEAD;
        if (g->state_timer < 0xFFFF)
            g->state_timer++;
        if (g->state_timer > G_TICK_HZ && (pressed & (BTN_FIRE | BTN_START)))
            game_reset(g);
        return;
    }

    if (pressed & BTN_START) {
        game_reset(g);
        return;
    }

    move_player(g, in);

    if (g->fire_cooldown)
        g->fire_cooldown--;
    if ((in->buttons & BTN_FIRE) && g->fire_cooldown == 0) {
        if (g->ammo > 0)
            fire(g);
        else if (pressed & BTN_FIRE)
            g->empty_click = 20;
    }

    pick_up(g);

    for (i = 0; i < g->n_enemies; i++, e++) {
        guard_tick(g, e);
        if (g->state != GS_PLAY)
            break;
    }

    if (g->state == GS_PLAY && g->kills >= g->total) {
        g->state = GS_WON;
        g->state_timer = 0;
        g->score += rc_imul(g->health, 5);     /* bonus for health left */
    }
}
