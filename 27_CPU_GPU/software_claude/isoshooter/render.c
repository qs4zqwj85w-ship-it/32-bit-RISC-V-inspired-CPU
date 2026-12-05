/* ===========================================================================
 *  render.c -- ISO SIEGE: isometric view through draw.h (no MMIO)
 * ---------------------------------------------------------------------------
 *  Tiles are 32 x 16 pixel diamonds: world +x goes down-right on screen and
 *  +y down-left, so a world point (x, y) lands at
 *      screen x = (x - y) * 16,   screen y = (x + y) * 8      (+ camera)
 *  Walls and crates are blocks: a lit top diamond and two shaded side faces,
 *  all GPU triangles.  Faces hidden by a neighbouring wall are skipped.
 *
 *  DRAW ORDER (painter's algorithm, back to front): the floor first, then
 *  diagonal by diagonal (x + y = d, from the top of the screen down) the
 *  blocks on that diagonal followed by everything standing just behind the
 *  next diagonal.  So a wall in front of a drone covers it, and a drone in
 *  front of a wall covers the wall.
 * ==========================================================================*/
#include "render.h"
#include "draw.h"
#include "palette.h"

#define SCREEN_W  320
#define SCREEN_H  240
#define HUD_Y     220
#define CX        (SCREEN_W / 2)
#define VIEW_CY   112                    /* where the player appears */
#define WALL_H    22
#define CRATE_H   13
#define N_DIAG    (MAP_W + MAP_H - 1)

#include "text.inc"

/* ==========================================================================
 *  Colours
 * ========================================================================*/
#define C_FLOOR_A   RGB( 74,  78,  88)
#define C_FLOOR_B   RGB( 66,  70,  80)
#define C_SHADOW    RGB( 44,  46,  54)
#define C_WALL_TOP  RGB(160, 162, 174)
#define C_WALL_L    RGB(118, 120, 136)
#define C_WALL_R    RGB( 86,  88, 104)
#define C_WALL_EDGE RGB(190, 192, 204)
#define C_CRATE_TOP RGB(188, 140,  76)
#define C_CRATE_IN  RGB(160, 116,  60)
#define C_CRATE_L   RGB(146, 104,  54)
#define C_CRATE_R   RGB(112,  80,  42)
#define C_PAD_A     RGB(120,  40, 140)
#define C_PAD_B     RGB(170,  70, 190)
#define C_TEXT      RGB(236, 236, 236)
#define C_WARN      RGB(255,  80,  64)
#define C_GOLD      RGB(255, 210,  70)
#define C_CYAN      RGB( 90, 220, 240)

static const uint16_t part_color[PC_COUNT] = {
    RGB(255, 236, 120),   /* PC_SPARK  */
    RGB(255, 110,  60),   /* PC_DRONE  */
    RGB(190, 110, 240),   /* PC_GUNNER */
    RGB(230,  40,  40),   /* PC_HURT   */
    RGB(120, 255, 140),   /* PC_PICK   */
    RGB(150, 150, 160),   /* PC_DUST   */
};

static int offx, offy;                   /* screen position of world origin */

static int32_t isqrt(int32_t v)
{
    int32_t r = 0, bit = 1 << 30;

    if (v <= 0)
        return 0;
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

/* world Q16.16 -> screen pixels */
static int scr_x(int32_t x, int32_t y) { return offx + (((x - y) * 16) >> 16); }
static int scr_y(int32_t x, int32_t y) { return offy + (((x + y) * 8) >> 16); }

static void diamond(int cx, int cy, int hw, int hh, uint16_t c)
{
    draw_tri(cx, cy - hh, cx + hw, cy, cx, cy + hh, c);
    draw_tri(cx, cy - hh, cx, cy + hh, cx - hw, cy, c);
}

static void quad(int x0, int y0, int x1, int y1, int x2, int y2, int x3, int y3, uint16_t c)
{
    draw_tri(x0, y0, x1, y1, x2, y2, c);
    draw_tri(x0, y0, x2, y2, x3, y3, c);
}

/* A line `w` pixels thick, as two triangles. */
static void thick_line(int x0, int y0, int x1, int y1, int w, uint16_t c)
{
    int dx = x1 - x0, dy = y1 - y0;
    int len = isqrt(dx * dx + dy * dy);
    int nx, ny;

    if (len == 0)
        return;
    nx = (-dy * w) / (2 * len);
    ny = (dx * w) / (2 * len);
    if (nx == 0 && ny == 0)
        ny = 1;
    quad(x0 + nx, y0 + ny, x1 + nx, y1 + ny, x1 - nx, y1 - ny, x0 - nx, y0 - ny, c);
}

/* World direction (Q16.16 unit vector) -> screen direction scaled to `len` px. */
static void screen_dir(int32_t ux, int32_t uy, int len, int *dx, int *dy)
{
    int32_t sx = (ux - uy) * 2, sy = ux + uy;            /* isometric, 2:1 */
    int32_t m = isqrt((sx >> 8) * (sx >> 8) + (sy >> 8) * (sy >> 8));

    if (m == 0) {
        *dx = len;
        *dy = 0;
        return;
    }
    *dx = ((sx >> 8) * len) / m;
    *dy = ((sy >> 8) * len) / m;
}

/* ==========================================================================
 *  Floor and blocks
 * ========================================================================*/
static int tile_visible(int sx, int sy)
{
    return sx + 16 >= 0 && sx - 16 < SCREEN_W && sy + 16 >= 0 && sy - WALL_H < HUD_Y;
}

static void draw_floor(const game_t *g)
{
    int tx, ty;

    draw_clear(C_FLOOR_A);
    for (ty = 0; ty < MAP_H; ty++)
        for (tx = 0; tx < MAP_W; tx++) {
            int t = g_tile(tx, ty);
            int sx = offx + (tx - ty) * 16, sy = offy + (tx + ty) * 8;

            if (t == T_WALL || t == T_CRATE || !tile_visible(sx, sy))
                continue;
            if (t == T_PAD) {
                diamond(sx, sy + 8, 16, 8, ((g->ticks >> 4) & 1) ? C_PAD_B : C_PAD_A);
                diamond(sx, sy + 8, 8, 4, C_FLOOR_A);
            } else if ((tx + ty) & 1)
                diamond(sx, sy + 8, 16, 8, C_FLOOR_B);
        }
}

static void draw_block(int tx, int ty)
{
    int t  = g_tile(tx, ty);
    int sx = offx + (tx - ty) * 16, sy = offy + (tx + ty) * 8;
    int h  = (t == T_CRATE) ? CRATE_H : WALL_H;
    int crate = t == T_CRATE;

    if (!tile_visible(sx, sy))
        return;
    /* front-left face (edge W-S), unless a wall stands in front of it */
    if (g_tile(tx, ty + 1) != T_WALL && ty + 1 < MAP_H)
        quad(sx - 16, sy + 8 - h, sx, sy + 16 - h, sx, sy + 16, sx - 16, sy + 8,
             crate ? C_CRATE_L : C_WALL_L);
    /* front-right face (edge S-E) */
    if (g_tile(tx + 1, ty) != T_WALL && tx + 1 < MAP_W)
        quad(sx, sy + 16 - h, sx + 16, sy + 8 - h, sx + 16, sy + 8, sx, sy + 16,
             crate ? C_CRATE_R : C_WALL_R);
    /* top: a light rim with the top colour inside (walls), or a lid (crates) */
    if (crate) {
        diamond(sx, sy + 8 - h, 16, 8, C_CRATE_TOP);
        diamond(sx, sy + 8 - h, 10, 5, C_CRATE_IN);
    } else {
        diamond(sx, sy + 8 - h, 16, 8, C_WALL_EDGE);
        diamond(sx, sy + 8 - h, 13, 6, C_WALL_TOP);
    }
}

/* ==========================================================================
 *  Things standing in the world
 * ========================================================================*/
enum { K_PLAYER, K_ENEMY, K_BULLET, K_PART, K_PICKUP };

#define MAX_THINGS (1 + MAX_ENEMIES + MAX_BULLETS + MAX_PARTICLES + MAX_PICKUPS)

static int16_t head[N_DIAG];
static int16_t nxt[MAX_THINGS];
static uint8_t kind[MAX_THINGS], idx[MAX_THINGS];
static int     n_things;

static void add_thing(int32_t x, int32_t y, int k, int i)
{
    int d = ((x + y) >> 16) - 1;

    if (n_things >= MAX_THINGS)
        return;
    if (d < 0) d = 0;
    if (d >= N_DIAG) d = N_DIAG - 1;
    kind[n_things] = (uint8_t)k;
    idx[n_things] = (uint8_t)i;
    nxt[n_things] = head[d];
    head[d] = (int16_t)n_things;
    n_things++;
}

static void shadow(int sx, int sy, int hw)
{
    diamond(sx, sy, hw, hw >> 1, C_SHADOW);
}

static void draw_player(const game_t *g)
{
    int sx = scr_x(g->px, g->py), sy = scr_y(g->px, g->py);
    int gdx, gdy, step = 0, behind;
    uint16_t body = g->hurt & 2 ? RGB(255, 200, 200) : RGB(60, 122, 222);

    if (g->state == GS_OVER)
        return;
    shadow(sx, sy, 9);
    if (g->moving)
        step = ((g->walk_phase >> 4) & 1) ? 1 : -1;
    screen_dir(g->aim_x, g->aim_y, 13, &gdx, &gdy);
    behind = gdy < 0;                    /* aiming up the screen: gun behind body */

    if (behind)
        thick_line(sx, sy - 13, sx + gdx, sy - 13 + gdy, 3, RGB(40, 40, 46));
    draw_rect(sx - 4, sy - 8 + step, sx - 1, sy + 1, RGB(34, 50, 110));      /* legs  */
    draw_rect(sx + 1, sy - 8 - step, sx + 4, sy + 1, RGB(34, 50, 110));
    draw_rect(sx - 5, sy - 18, sx + 5, sy - 7, body);                         /* torso */
    draw_rect(sx - 5, sy - 18, sx - 2, sy - 7, RGB(46, 96, 180));
    draw_rect(sx - 3, sy - 23, sx + 3, sy - 17, RGB(232, 184, 144));         /* head  */
    draw_rect(sx - 3, sy - 25, sx + 3, sy - 21, RGB(30, 44, 96));            /* helmet */
    if (!behind)
        thick_line(sx, sy - 13, sx + gdx, sy - 13 + gdy, 3, RGB(40, 40, 46));
    if (g->gun_frame > 2)
        diamond(sx + gdx + (gdx >> 2), sy - 13 + gdy + (gdy >> 2), 4, 4, RGB(255, 236, 120));
    if (g->dash_t)
        diamond(sx, sy - 12, 9, 13, C_CYAN);                                 /* dash glow */
}

static void draw_enemy(const game_t *g, const enemy_t *e, int i)
{
    int sx = scr_x(e->x, e->y), sy = scr_y(e->x, e->y);

    if (e->spawn) {                                /* materialising: flicker */
        if ((e->spawn >> 2) & 1)
            diamond(sx, sy - 10, 6 + (40 - e->spawn) / 5, 10, C_PAD_B);
        return;
    }
    if (e->type == EN_DRONE) {
        int bob = ((g->ticks + (uint32_t)i * 9) >> 3) & 3;
        int cy  = sy - 13 - (bob == 3 ? 1 : bob);
        uint16_t lit  = e->flash ? RGB(255, 255, 255) : RGB(234, 84, 56);
        uint16_t dark = e->flash ? RGB(230, 230, 230) : RGB(164, 48, 36);

        shadow(sx, sy, 6);
        draw_tri(sx, cy - 9, sx - 8, cy, sx, cy + 8, lit);
        draw_tri(sx, cy - 9, sx, cy + 8, sx + 8, cy, dark);
        draw_rect(sx - 2, cy - 2, sx + 3, cy + 1, RGB(255, 230, 90));       /* eye */
    } else {
        int32_t dx = g->px - e->x, dy = g->py - e->y, d = g_dist(dx, dy);
        int gdx = 0, gdy = 0;
        uint16_t body = e->flash ? RGB(255, 255, 255) : RGB(150, 82, 204);

        shadow(sx, sy, 10);
        if (d > 0x200) {
            int32_t inv = (int32_t)(0xFFFFFFFFu / (uint32_t)d);
            screen_dir((int32_t)(((int64_t)dx * inv) >> 16),
                       (int32_t)(((int64_t)dy * inv) >> 16), 12, &gdx, &gdy);
        }
        if (gdy < 0)
            thick_line(sx, sy - 16, sx + gdx, sy - 16 + gdy, 4, RGB(34, 30, 40));
        draw_rect(sx - 6, sy - 9, sx - 2, sy + 1, RGB(84, 46, 120));          /* legs */
        draw_rect(sx + 2, sy - 9, sx + 6, sy + 1, RGB(84, 46, 120));
        draw_rect(sx - 7, sy - 22, sx + 7, sy - 8, body);                     /* body */
        draw_rect(sx + 3, sy - 22, sx + 7, sy - 8, RGB(112, 60, 160));
        draw_rect(sx - 5, sy - 26, sx + 5, sy - 21, RGB(190, 140, 236));     /* dome */
        draw_rect(sx - 2, sy - 25, sx + 2, sy - 23, RGB(255, 60, 60));       /* eye  */
        if (gdy >= 0)
            thick_line(sx, sy - 16, sx + gdx, sy - 16 + gdy, 4, RGB(34, 30, 40));
        if (e->timer < 5)
            diamond(sx + gdx, sy - 16 + gdy, 4, 4, RGB(255, 140, 60));      /* muzzle */
    }
}

static void draw_bullet(const bullet_t *b)
{
    int sx = scr_x(b->x, b->y), sy = scr_y(b->x, b->y) - 13;

    if (b->hostile) {
        draw_rect(sx - 3, sy - 3, sx + 3, sy + 3, RGB(255, 120, 50));
        draw_rect(sx - 1, sy - 1, sx + 2, sy + 2, RGB(255, 240, 200));
    } else {
        int tx = scr_x(b->x - b->vx, b->y - b->vy), ty = scr_y(b->x - b->vx, b->y - b->vy) - 13;

        thick_line(tx, ty, sx, sy, 2, RGB(255, 220, 110));
        draw_rect(sx - 1, sy - 1, sx + 2, sy + 2, RGB(255, 255, 220));
    }
}

static void draw_part(const particle_t *p)
{
    int sx = scr_x(p->x, p->y), sy = scr_y(p->x, p->y) - (p->z >> 4);

    draw_rect(sx - 1, sy - 1, sx + 1 + (p->life > 12), sy + 1 + (p->life > 12),
              part_color[p->color < PC_COUNT ? p->color : 0]);
}

static void draw_pickup(const game_t *g, const pickup_t *k)
{
    int sx = scr_x(k->x, k->y), sy = scr_y(k->x, k->y);
    int bob = ((g->ticks >> 3) & 3) == 3 ? 1 : (int)((g->ticks >> 3) & 3);

    if (k->life < 120 && ((k->life >> 3) & 1))
        return;                                    /* blinking: about to vanish */
    shadow(sx, sy, 6);
    diamond(sx, sy - 9 - bob, 7, 7, RGB(240, 240, 240));
    draw_rect(sx - 1, sy - 13 - bob, sx + 2, sy - 4 - bob, RGB(220, 30, 30));
    draw_rect(sx - 4, sy - 10 - bob, sx + 5, sy - 7 - bob, RGB(220, 30, 30));
}

static void draw_world(const game_t *g)
{
    int d, i, tx;

    for (d = 0; d < N_DIAG; d++)
        head[d] = -1;
    n_things = 0;
    add_thing(g->px, g->py, K_PLAYER, 0);
    for (i = 0; i < MAX_ENEMIES; i++)
        if (g->enemies[i].type != EN_NONE)
            add_thing(g->enemies[i].x, g->enemies[i].y, K_ENEMY, i);
    for (i = 0; i < MAX_BULLETS; i++)
        if (g->bullets[i].life)
            add_thing(g->bullets[i].x, g->bullets[i].y, K_BULLET, i);
    for (i = 0; i < MAX_PARTICLES; i++)
        if (g->parts[i].life)
            add_thing(g->parts[i].x, g->parts[i].y, K_PART, i);
    for (i = 0; i < MAX_PICKUPS; i++)
        if (g->pickups[i].life)
            add_thing(g->pickups[i].x, g->pickups[i].y, K_PICKUP, i);

    for (d = 0; d < N_DIAG; d++) {
        int t0 = d - (MAP_H - 1) > 0 ? d - (MAP_H - 1) : 0;
        int t1 = d < MAP_W - 1 ? d : MAP_W - 1;

        for (tx = t0; tx <= t1; tx++)
            if (g_solid(tx, d - tx))
                draw_block(tx, d - tx);
        for (i = head[d]; i >= 0; i = nxt[i]) {
            switch (kind[i]) {
            case K_PLAYER: draw_player(g); break;
            case K_ENEMY:  draw_enemy(g, &g->enemies[idx[i]], idx[i]); break;
            case K_BULLET: draw_bullet(&g->bullets[idx[i]]); break;
            case K_PART:   draw_part(&g->parts[idx[i]]); break;
            default:       draw_pickup(g, &g->pickups[idx[i]]); break;
            }
        }
    }
}

/* ==========================================================================
 *  Status bar and messages
 * ========================================================================*/
static void draw_border(int t, uint16_t c)
{
    draw_rect(0, 0, SCREEN_W, t, c);
    draw_rect(0, HUD_Y - t, SCREEN_W, HUD_Y, c);
    draw_rect(0, t, t, HUD_Y - t, c);
    draw_rect(SCREEN_W - t, t, SCREEN_W, HUD_Y - t, c);
}

static void draw_hud(const game_t *g)
{
    char buf[16];
    int w;

    draw_rect(0, HUD_Y, SCREEN_W, SCREEN_H, RGB(24, 26, 36));
    draw_rect(0, HUD_Y, SCREEN_W, HUD_Y + 2, RGB(90, 96, 124));

    /* health bar */
    draw_text(6, 226, 2, "HP", C_TEXT);
    draw_rect(30, 226, 132, 236, RGB(60, 20, 20));
    w = g->hp > 0 ? g->hp : 0;
    draw_rect(31, 227, 31 + w, 235, g->hp < 30 ? C_WARN : RGB(80, 210, 100));

    /* dash ready */
    draw_rect(140, 226, 150, 236, g->dash_cool ? RGB(40, 60, 70) : C_CYAN);

    /* wave and score */
    draw_text(160, 226, 2, "WAVE", C_GOLD);
    fmt_uint(buf, g->wave, 1);
    draw_text(200, 226, 2, buf, C_TEXT);
    fmt_uint(buf, (uint32_t)g->score, 1);
    draw_text(314 - text_width(buf, 2), 226, 2, buf, C_GOLD);
}

void render_init(void)
{
}

void render_frame(const game_t *g)
{
    offx = CX - (g->cam_sx >> 16);
    offy = VIEW_CY - (g->cam_sy >> 16);

    draw_floor(g);
    draw_world(g);

    if (g->hurt)
        draw_border(2 + (g->hurt >> 2), C_WARN);
    draw_hud(g);

    if (g->state == GS_OVER) {
        char line[32] = "WAVE ";
        int n;

        draw_border(8, RGB(140, 0, 0));
        draw_banner(56, 5, "GAME OVER", C_WARN);
        fmt_uint(line + 5, g->wave, 1);
        n = text_len(line);
        line[n] = ' '; line[n + 1] = ' ';
        fmt_uint(line + n + 2, (uint32_t)g->score, 1);
        draw_banner(110, 2, line, C_TEXT);
        if (g->over_timer > TICK_HZ && ((g->over_timer >> 4) & 1))
            draw_banner(140, 2, "PRESS FIRE", C_TEXT);
    } else if (g->msg_timer) {
        char line[16] = "WAVE ";

        fmt_uint(line + 5, g->wave, 1);
        draw_banner(40, 4, line, C_GOLD);
    } else if (g->wave == 0) {
        draw_banner(40, 2, "GET READY", C_TEXT);
    }
}
