/* ===========================================================================
 *  game.c -- ISO SIEGE game rules (see game.h)
 * ==========================================================================*/
#include "game.h"
#include "palette.h"

/* ---- the arena: '#' wall, 'c' crate, 'S' enemy spawn pad, 'P' player ----- */
const char *const g_map[MAP_H] = {
    "########################",
    "#..........##..........#",
    "#..S.......##.......S..#",
    "#......................#",
    "#...cc............cc...#",
    "#...c..............c...#",
    "#......###....###......#",
    "#......#........#......#",
    "#......#........#......#",
    "#..........cc..........#",
    "#..........P...........#",
    "#......................#",
    "#....##..........##....#",
    "#....##..........##....#",
    "#......................#",
    "#......#........#......#",
    "#......###....###......#",
    "#..........cc..........#",
    "#...c..............c...#",
    "#...cc............cc...#",
    "#......................#",
    "#..S.......##.......S..#",
    "#..........##..........#",
    "########################",
};

/* ---- tuning (per tick) --------------------------------------------------- */
#define P_SPEED      FX(0.068)      /* 4.1 tiles/s at full stick */
#define P_RADIUS     FX(0.28)
#define BULLET_SPEED FX(0.32)
#define E_RADIUS     FX(0.28)
#define DRONE_SPEED  FX(0.046)
#define GUN_SPEED    FX(0.030)
#define EBULLET_SPEED FX(0.135)

static int32_t fx_mul(int32_t a, int32_t b)
{
    return (int32_t)(((int64_t)a * b) >> 16);
}

static uint32_t rnd(game_t *g)
{
    uint32_t x = g->rng;

    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    g->rng = x;
    return x;
}

static int32_t iabs(int32_t v) { return v < 0 ? -v : v; }

static uint32_t isqrt(uint32_t v)
{
    uint32_t r = 0, bit = 1u << 30;

    while (bit > v)
        bit >>= 2;
    while (bit) {
        if (v >= r + bit) {
            v -= r + bit;
            r = (r >> 1) + bit;
        } else
            r >>= 1;
        bit >>= 2;
    }
    return r;
}

/* ---- map queries ----------------------------------------------------------*/
int g_tile(int tx, int ty)
{
    char c;

    if (tx < 0 || ty < 0 || tx >= MAP_W || ty >= MAP_H)
        return T_WALL;
    c = g_map[ty][tx];
    return c == '#' ? T_WALL : c == 'c' ? T_CRATE : c == 'S' ? T_PAD : T_FLOOR;
}

int g_solid(int tx, int ty)
{
    int t = g_tile(tx, ty);

    return t == T_WALL || t == T_CRATE;
}

int g_blocked(int32_t x, int32_t y, int32_t r)
{
    int x0 = (x - r) >> 16, x1 = (x + r) >> 16;
    int y0 = (y - r) >> 16, y1 = (y + r) >> 16;

    return g_solid(x0, y0) || g_solid(x1, y0) || g_solid(x0, y1) || g_solid(x1, y1);
}

int g_line_clear(int32_t x0, int32_t y0, int32_t x1, int32_t y1)
{
    int32_t sx = (x1 - x0) / 48, sy = (y1 - y0) / 48;
    int k;

    for (k = 1; k < 48; k++) {
        x0 += sx;
        y0 += sy;
        if (g_solid(x0 >> 16, y0 >> 16))
            return 0;
    }
    return 1;
}

int32_t g_dist(int32_t dx, int32_t dy)
{
    int32_t a = iabs(dx), b = iabs(dy);

    if (a < b) { int32_t t = a; a = b; b = t; }
    return a + (b >> 2) + (b >> 3);
}

int g_alive_enemies(const game_t *g)
{
    int i, n = 0;

    for (i = 0; i < MAX_ENEMIES; i++)
        n += g->enemies[i].type != EN_NONE;
    return n;
}

/* Move with wall sliding, one axis at a time. */
static void slide(int32_t *x, int32_t *y, int32_t dx, int32_t dy, int32_t r)
{
    if (!g_blocked(*x + dx, *y, r))
        *x += dx;
    if (!g_blocked(*x, *y + dy, r))
        *y += dy;
}

/* Screen-direction stick -> unit world vector (Q16.16).  Isometric screen
 * axes: world +x is screen (+2, +1), world +y is screen (-2, +1), so a screen
 * vector (sx, sy) is world (sx + 2 sy, -sx + 2 sy) up to a scale.
 * Returns the stick's strength 0..127 (0: inside the dead zone). */
static int stick_to_world(int sx, int sy, int32_t *ux, int32_t *uy)
{
    int32_t wx = sx + 2 * sy, wy = -sx + 2 * sy;
    uint32_t m = isqrt((uint32_t)(sx * sx + sy * sy));
    uint32_t len = isqrt((uint32_t)(wx * wx + wy * wy));

    if (m < 12 || len == 0)
        return 0;
    *ux = wx * 65536 / (int32_t)len;
    *uy = wy * 65536 / (int32_t)len;
    return m > 127 ? 127 : (int)m;
}

/* ---- particles, pickups -------------------------------------------------- */
static void burst(game_t *g, int32_t x, int32_t y, int n, uint8_t color, int32_t speed)
{
    int i;

    for (i = 0; i < MAX_PARTICLES && n > 0; i++) {
        particle_t *p = &g->parts[i];
        uint32_t r;

        if (p->life)
            continue;
        r = rnd(g);
        p->x = x;
        p->y = y;
        p->vx = fx_mul((int32_t)(r & 0xFFFF) - 0x8000, speed) * 2;
        p->vy = fx_mul((int32_t)((r >> 16) & 0xFFFF) - 0x8000, speed) * 2;
        p->z  = (int16_t)(8 << 4);
        p->vz = (int16_t)(10 + (rnd(g) & 15));
        p->life = (uint8_t)(16 + (rnd(g) & 15));
        p->color = color;
        n--;
    }
}

static void drop_pickup(game_t *g, int32_t x, int32_t y)
{
    int i;

    for (i = 0; i < MAX_PICKUPS; i++)
        if (!g->pickups[i].life) {
            g->pickups[i].x = x;
            g->pickups[i].y = y;
            g->pickups[i].life = 10 * TICK_HZ;
            return;
        }
}

/* ---- waves ---------------------------------------------------------------- */
static void start_wave(game_t *g)
{
    g->wave++;
    g->to_spawn = (uint16_t)(3 + 2 * g->wave);
    g->spawn_timer = 30;
    g->msg_timer = 2 * TICK_HZ;
}

static void spawn_enemy(game_t *g)
{
    int pads[8][2], np = 0, tx, ty, i, k;
    enemy_t *e = 0;

    for (i = 0; i < MAX_ENEMIES; i++)
        if (g->enemies[i].type == EN_NONE) {
            e = &g->enemies[i];
            break;
        }
    if (!e)
        return;
    for (ty = 0; ty < MAP_H; ty++)
        for (tx = 0; tx < MAP_W; tx++)
            if (g_tile(tx, ty) == T_PAD && np < 8) {
                pads[np][0] = tx;
                pads[np][1] = ty;
                np++;
            }
    if (!np)
        return;
    k = (int)(rnd(g) % (uint32_t)np);
    e->x = (pads[k][0] << 16) + FX_ONE / 2;
    e->y = (pads[k][1] << 16) + FX_ONE / 2;
    if (g->wave >= 2 && (rnd(g) % (g->wave >= 4 ? 3u : 4u)) == 0) {
        e->type = EN_GUNNER;
        e->hp = 5;
    } else {
        e->type = EN_DRONE;
        e->hp = 2;
    }
    e->cooldown = (int16_t)(40 + (rnd(g) & 31));
    e->timer = 0;
    e->flash = 0;
    e->strafe = (rnd(g) & 1) ? 1 : -1;
    e->spawn = 40;
    g->to_spawn--;
}

/* ---- reset ---------------------------------------------------------------- */
void game_reset(game_t *g)
{
    uint32_t seed = g->rng ? g->rng : 0x9E3779B9u;
    uint8_t  god = g->god;
    uint8_t *p = (uint8_t *)g;
    uint32_t i;
    int tx, ty;

    for (i = 0; i < sizeof *g; i++)
        p[i] = 0;
    g->rng = seed;
    g->god = god;
    for (ty = 0; ty < MAP_H; ty++)
        for (tx = 0; tx < MAP_W; tx++)
            if (g_map[ty][tx] == 'P') {
                g->px = (tx << 16) + FX_ONE / 2;
                g->py = (ty << 16) + FX_ONE / 2;
            }
    g->hp = P_MAX_HP;
    g->aim_x = FX(0.7071);
    g->aim_y = -FX(0.7071);           /* up-right on screen */
    g->cam_sx = (g->px - g->py) * 16;
    g->cam_sy = (g->px + g->py) * 8;
    g->state = GS_PLAY;
    g->prev_buttons = 0xFF;
    g->wave_break = TICK_HZ;
}

/* ---- player ---------------------------------------------------------------- */
static void hurt_player(game_t *g, int dmg, int32_t from_x, int32_t from_y)
{
    if (g->dash_t || g->god || g->state != GS_PLAY)
        return;
    g->hp = (int16_t)(g->hp - dmg);
    g->hurt = 14;
    burst(g, g->px, g->py, 5, PC_HURT, FX(0.05));
    (void)from_x; (void)from_y;
    if (g->hp <= 0) {
        g->hp = 0;
        g->state = GS_OVER;
        g->over_timer = 0;
        burst(g, g->px, g->py, 24, PC_HURT, FX(0.09));
    }
}

static void fire_bullet(game_t *g, int32_t x, int32_t y, int32_t ux, int32_t uy,
                        int32_t speed, int life, int hostile)
{
    int i;

    for (i = 0; i < MAX_BULLETS; i++) {
        bullet_t *b = &g->bullets[i];

        if (b->life)
            continue;
        b->x = x;
        b->y = y;
        b->vx = fx_mul(ux, speed);
        b->vy = fx_mul(uy, speed);
        b->life = (int16_t)life;
        b->hostile = (uint8_t)hostile;
        return;
    }
}

static void player_tick(game_t *g, const g_input_t *in, uint8_t pressed)
{
    int32_t ux = 0, uy = 0, ax, ay;
    int m = stick_to_world(in->mx, in->my, &ux, &uy);
    int a = stick_to_world(in->ax, in->ay, &ax, &ay);
    int firing;

    if (g->dash_cool) g->dash_cool--;
    if (g->dash_t)    g->dash_t--;
    if ((pressed & BTN_DASH) && !g->dash_cool && m) {
        g->dash_t = P_DASH_TICKS;
        g->dash_cool = P_DASH_COOL;
        burst(g, g->px, g->py, 4, PC_DUST, FX(0.03));
    }

    g->moving = m != 0;
    if (m) {
        int32_t sp = P_SPEED * m / 127;

        if (g->dash_t)
            sp = P_SPEED * 27 / 10;
        slide(&g->px, &g->py, fx_mul(ux, sp), fx_mul(uy, sp), P_RADIUS);
        g->walk_phase = (uint16_t)(g->walk_phase + 3 + m / 16);
    }

    /* aim: the right stick if pushed, otherwise the way we walk */
    if (a) {
        g->aim_x = ax;
        g->aim_y = ay;
    } else if (m) {
        g->aim_x = ux;
        g->aim_y = uy;
    }
    firing = (in->buttons & BTN_FIRE) || a > 80;

    if (g->fire_cool)  g->fire_cool--;
    if (g->gun_frame)  g->gun_frame--;
    if (firing && !g->fire_cool) {
        fire_bullet(g, g->px + fx_mul(g->aim_x, FX(0.45)), g->py + fx_mul(g->aim_y, FX(0.45)),
                    g->aim_x, g->aim_y, BULLET_SPEED, 40, 0);
        g->fire_cool = P_FIRE_TICKS;
        g->gun_frame = 4;
    }
}

/* ---- enemies ---------------------------------------------------------------- */
static void enemy_tick(game_t *g, enemy_t *e)
{
    int32_t dx, dy, d, ux = 0, uy = 0, mvx = 0, mvy = 0;

    if (e->spawn) {
        e->spawn--;
        return;
    }
    if (e->flash) e->flash--;
    if (e->cooldown > 0) e->cooldown--;
    e->timer++;

    dx = g->px - e->x;
    dy = g->py - e->y;
    d  = g_dist(dx, dy);
    if (d > 0x200) {
        /* 1/d in Q16.16 is 2^32 / d: one 32-bit divide (a 64-bit divide would
         * need a library routine the image does not have) */
        int32_t inv = (int32_t)(0xFFFFFFFFu / (uint32_t)d);

        ux = fx_mul(dx, inv);
        uy = fx_mul(dy, inv);
    }

    if (e->type == EN_DRONE) {
        mvx = fx_mul(ux, DRONE_SPEED);
        mvy = fx_mul(uy, DRONE_SPEED);
        if (d < FX(0.6) && e->cooldown == 0 && g->state == GS_PLAY) {
            hurt_player(g, 10, e->x, e->y);
            e->cooldown = 45;
            mvx = -mvx * 6;                     /* bounce back */
            mvy = -mvy * 6;
        }
    } else {
        int32_t s;

        if (d > FX(6.5))
            s = GUN_SPEED;                      /* close in */
        else if (d < FX(3.5))
            s = -GUN_SPEED;                     /* back off */
        else
            s = 0;
        if ((e->timer & 127) == 0 && (rnd(g) & 1))
            e->strafe = (int8_t)-e->strafe;
        mvx = fx_mul(ux, s) - fx_mul(uy, GUN_SPEED) * e->strafe;
        mvy = fx_mul(uy, s) + fx_mul(ux, GUN_SPEED) * e->strafe;
        if (e->cooldown == 0 && d < FX(10) && g->state == GS_PLAY) {
            if (g_line_clear(e->x, e->y, g->px, g->py)) {
                fire_bullet(g, e->x + fx_mul(ux, FX(0.4)), e->y + fx_mul(uy, FX(0.4)),
                            ux, uy, EBULLET_SPEED, 100, 1);
                e->cooldown = (int16_t)(70 + (rnd(g) % 50u));
                e->timer = 0;
            } else
                e->cooldown = 15;               /* look again soon */
        }
    }
    {
        int32_t ox = e->x, oy = e->y;

        slide(&e->x, &e->y, mvx, mvy, E_RADIUS);
        /* Wedged on a corner (wanted to move, could not): step towards the
         * centre of its own tile, which is always clear, to get round it. */
        if (e->x == ox && e->y == oy && (mvx || mvy)) {
            int32_t cx = (e->x & ~0xFFFF) + FX_ONE / 2, cy = (e->y & ~0xFFFF) + FX_ONE / 2;
            int32_t step = e->type == EN_DRONE ? DRONE_SPEED : GUN_SPEED;

            slide(&e->x, &e->y, cx > e->x ? step : cx < e->x ? -step : 0,
                  cy > e->y ? step : cy < e->y ? -step : 0, E_RADIUS);
        }
    }
}

static void separate(game_t *g)
{
    int i, j;

    for (i = 0; i < MAX_ENEMIES; i++) {
        enemy_t *a = &g->enemies[i];

        if (a->type == EN_NONE || a->spawn)
            continue;
        for (j = i + 1; j < MAX_ENEMIES; j++) {
            enemy_t *b = &g->enemies[j];
            int32_t dx, dy;

            if (b->type == EN_NONE || b->spawn)
                continue;
            dx = b->x - a->x;
            dy = b->y - a->y;
            if (iabs(dx) < FX(0.55) && iabs(dy) < FX(0.55)) {
                int32_t px = dx >= 0 ? FX(0.02) : -FX(0.02);
                int32_t py = dy >= 0 ? FX(0.02) : -FX(0.02);

                slide(&a->x, &a->y, -px, -py, E_RADIUS);
                slide(&b->x, &b->y, px, py, E_RADIUS);
            }
        }
    }
}

static void kill_enemy(game_t *g, enemy_t *e)
{
    burst(g, e->x, e->y, 14, e->type == EN_DRONE ? PC_DRONE : PC_GUNNER, FX(0.08));
    g->score += e->type == EN_DRONE ? 10 : 25;
    g->kills++;
    if ((rnd(g) % 100u) < 12u)
        drop_pickup(g, e->x, e->y);
    e->type = EN_NONE;
}

static void bullets_tick(game_t *g)
{
    int i, j;

    for (i = 0; i < MAX_BULLETS; i++) {
        bullet_t *b = &g->bullets[i];

        if (!b->life)
            continue;
        b->life--;
        b->x += b->vx;
        b->y += b->vy;
        if (g_solid(b->x >> 16, b->y >> 16)) {
            burst(g, b->x - b->vx, b->y - b->vy, 3, PC_SPARK, FX(0.03));
            b->life = 0;
            continue;
        }
        if (b->hostile) {
            if (iabs(b->x - g->px) < FX(0.33) && iabs(b->y - g->py) < FX(0.33) &&
                g->state == GS_PLAY && !g->dash_t) {
                hurt_player(g, 8, b->x, b->y);
                b->life = 0;
            }
            continue;
        }
        for (j = 0; j < MAX_ENEMIES; j++) {
            enemy_t *e = &g->enemies[j];

            if (e->type == EN_NONE || e->spawn)
                continue;
            if (iabs(b->x - e->x) < FX(0.42) && iabs(b->y - e->y) < FX(0.42)) {
                e->hp--;
                e->flash = 5;
                burst(g, b->x, b->y, 2, PC_SPARK, FX(0.03));
                if (e->hp <= 0)
                    kill_enemy(g, e);
                b->life = 0;
                break;
            }
        }
    }
}

static void parts_tick(game_t *g)
{
    int i;

    for (i = 0; i < MAX_PARTICLES; i++) {
        particle_t *p = &g->parts[i];

        if (!p->life)
            continue;
        p->life--;
        if (!g_solid((p->x + p->vx) >> 16, (p->y + p->vy) >> 16)) {
            p->x += p->vx;
            p->y += p->vy;
        }
        p->z = (int16_t)(p->z + p->vz);
        p->vz = (int16_t)(p->vz - 3);
        if (p->z < 0) {
            p->z = 0;
            p->vz = (int16_t)(-p->vz / 3);
            p->vx -= p->vx / 3;
            p->vy -= p->vy / 3;
        }
    }
}

static void pickups_tick(game_t *g)
{
    int i;

    for (i = 0; i < MAX_PICKUPS; i++) {
        pickup_t *k = &g->pickups[i];

        if (!k->life)
            continue;
        k->life--;
        if (g->state == GS_PLAY && g->hp < P_MAX_HP &&
            iabs(k->x - g->px) < FX(0.5) && iabs(k->y - g->py) < FX(0.5)) {
            g->hp = (int16_t)(g->hp + 25 > P_MAX_HP ? P_MAX_HP : g->hp + 25);
            burst(g, k->x, k->y, 8, PC_PICK, FX(0.04));
            k->life = 0;
        }
    }
}

/* ---- one tick ---------------------------------------------------------------- */
void game_tick(game_t *g, const g_input_t *in)
{
    uint8_t pressed = (uint8_t)(in->buttons & (uint8_t)~g->prev_buttons);
    int i;

    g->prev_buttons = in->buttons;
    g->ticks++;
    if (g->hurt)      g->hurt--;
    if (g->msg_timer) g->msg_timer--;

    if (g->state == GS_OVER) {
        if (g->over_timer < 0xFFFF)
            g->over_timer++;
        parts_tick(g);
        if (g->over_timer > TICK_HZ && (pressed & (BTN_FIRE | BTN_START))) {
            game_reset(g);
            return;
        }
    } else {
        if (pressed & BTN_START) {
            game_reset(g);
            return;
        }
        player_tick(g, in, pressed);

        /* waves */
        if (g->wave_break) {
            if (--g->wave_break == 0)
                start_wave(g);
        } else if (g->to_spawn) {
            if (g->spawn_timer)
                g->spawn_timer--;
            else if (g_alive_enemies(g) < MAX_ENEMIES - 2) {
                spawn_enemy(g);
                g->spawn_timer = (uint16_t)(g->wave >= 10 ? 20 : 50 - 3 * g->wave);
            }
        } else if (g_alive_enemies(g) == 0) {
            g->score += 50 * g->wave;
            g->wave_break = (uint16_t)(5 * TICK_HZ / 2);
        }

        for (i = 0; i < MAX_ENEMIES; i++)
            if (g->enemies[i].type != EN_NONE)
                enemy_tick(g, &g->enemies[i]);
        separate(g);
        bullets_tick(g);
        pickups_tick(g);
        parts_tick(g);
    }

    /* camera eases towards the player */
    {
        int32_t tx = (g->px - g->py) * 16, ty = (g->px + g->py) * 8;

        g->cam_sx += (tx - g->cam_sx) / 6;
        g->cam_sy += (ty - g->cam_sy) / 6;
    }
}
