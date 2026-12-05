/* ===========================================================================
 *  render.c -- see render.h.  No MMIO: only draw.h calls, so the host test
 *  renders exactly the same frames the board does.
 *
 *  Walls are textured: each 2-pixel ray column is drawn as one rectangle per
 *  colour run of its texture column (art.h), stretched to the wall height.
 *  Far walls (short columns) fall back to the texture's average colour, which
 *  is what they would blur to anyway, so distant walls stay cheap.
 *  Guards, pickups and the gun are pixel-art sprites drawn the same way.
 * ==========================================================================*/
#include "render.h"
#include "draw.h"
#include "art.h"

#define HUD_Y      212                  /* status bar occupies 212..239 */
#define CX         (RC_SCREEN_W / 2)
#define TEX_MIN_H  28                   /* below this wall height: flat colour */

/* ==========================================================================
 *  Colours and light
 * ========================================================================*/
#define C_CEILING  RGB( 56,  56,  60)
#define C_FLOOR    RGB(108, 106, 102)

/* Light falls off with distance in 5 steps (8/8 .. 4/8), and y faces are
 * drawn at 3/4 so corners read clearly. */
#define LIGHT_STEPS 5

static uint16_t scale565(uint16_t c, int num8)          /* c * num8 / 8 */
{
    uint32_t r = (c >> 11) & 0x1Fu, g = (c >> 5) & 0x3Fu, b = c & 0x1Fu;

    r = (r * (uint32_t)num8) >> 3;
    g = (g * (uint32_t)num8) >> 3;
    b = (b * (uint32_t)num8) >> 3;
    return (uint16_t)((r << 11) | (g << 5) | b);
}

static int light_step(int32_t d)
{
    return (d < 4 * RC_ONE) ? 0 : (d < 7 * RC_ONE) ? 1 : (d < 10 * RC_ONE) ? 2 :
           (d < 14 * RC_ONE) ? 3 : 4;
}

/* [texture][palette entry][side][light step] */
static uint16_t tex_shade[TEX_COUNT][TEX_PAL][2][LIGHT_STEPS];
static uint16_t avg_shade[TEX_COUNT][2][LIGHT_STEPS];
int render_art_errors;

void render_init(void)
{
    int t, k, s, l;

    render_art_errors = art_init();
    for (t = 1; t < TEX_COUNT; t++)
        for (s = 0; s < 2; s++)
            for (l = 0; l < LIGHT_STEPS; l++) {
                int num = (8 - l);

                if (s)
                    num = (num * 3) >> 2;
                for (k = 0; k < TEX_PAL; k++)
                    tex_shade[t][k][s][l] = scale565(tex_pal[t][k], num);
                avg_shade[t][s][l] = scale565(tex_avg[t], num);
            }
}

/* ==========================================================================
 *  3x5 pixel font (digits, capitals, a little punctuation)
 *  Each row is 3 bits: 4 = left pixel, 2 = middle, 1 = right.
 * ========================================================================*/
#define G(a, b, c, d, e) ((uint16_t)(((a) << 12) | ((b) << 9) | ((c) << 6) | ((d) << 3) | (e)))

static const uint16_t font[59] = {          /* ' ' (32) .. 'Z' (90) */
    [' ' - 32] = 0,
    ['!' - 32] = G(2, 2, 2, 0, 2),
    ['-' - 32] = G(0, 0, 7, 0, 0),
    ['/' - 32] = G(1, 1, 2, 4, 4),
    ['0' - 32] = G(7, 5, 5, 5, 7), ['1' - 32] = G(2, 6, 2, 2, 7),
    ['2' - 32] = G(7, 1, 7, 4, 7), ['3' - 32] = G(7, 1, 3, 1, 7),
    ['4' - 32] = G(5, 5, 7, 1, 1), ['5' - 32] = G(7, 4, 7, 1, 7),
    ['6' - 32] = G(7, 4, 7, 5, 7), ['7' - 32] = G(7, 1, 1, 2, 2),
    ['8' - 32] = G(7, 5, 7, 5, 7), ['9' - 32] = G(7, 5, 7, 1, 7),
    [':' - 32] = G(0, 2, 0, 2, 0),
    ['A' - 32] = G(2, 5, 7, 5, 5), ['B' - 32] = G(6, 5, 6, 5, 6),
    ['C' - 32] = G(3, 4, 4, 4, 3), ['D' - 32] = G(6, 5, 5, 5, 6),
    ['E' - 32] = G(7, 4, 6, 4, 7), ['F' - 32] = G(7, 4, 6, 4, 4),
    ['G' - 32] = G(3, 4, 5, 5, 3), ['H' - 32] = G(5, 5, 7, 5, 5),
    ['I' - 32] = G(7, 2, 2, 2, 7), ['J' - 32] = G(1, 1, 1, 5, 2),
    ['K' - 32] = G(5, 5, 6, 5, 5), ['L' - 32] = G(4, 4, 4, 4, 7),
    ['M' - 32] = G(5, 7, 7, 5, 5), ['N' - 32] = G(6, 5, 5, 5, 5),
    ['O' - 32] = G(2, 5, 5, 5, 2), ['P' - 32] = G(6, 5, 6, 4, 4),
    ['Q' - 32] = G(2, 5, 5, 7, 3), ['R' - 32] = G(6, 5, 6, 5, 5),
    ['S' - 32] = G(3, 4, 2, 1, 6), ['T' - 32] = G(7, 2, 2, 2, 2),
    ['U' - 32] = G(5, 5, 5, 5, 7), ['V' - 32] = G(5, 5, 5, 5, 2),
    ['W' - 32] = G(5, 5, 7, 7, 5), ['X' - 32] = G(5, 5, 2, 5, 5),
    ['Y' - 32] = G(5, 5, 2, 2, 2), ['Z' - 32] = G(7, 1, 2, 4, 7),
};

static int text_len(const char *s)
{
    int n = 0;

    while (s[n])
        n++;
    return n;
}

/* Width in pixels of a string at `scale` (4 columns per character, the last
 * one being the gap, which the final character does not need). */
static int text_width(const char *s, int scale)
{
    int n = text_len(s);

    return n ? rc_imul(n, scale << 2) - scale : 0;
}

/* One glyph row at a time, set pixels merged into runs: one rectangle per
 * run instead of one per pixel. */
static void draw_text(int x, int y, int scale, const char *s, uint16_t color)
{
    for (; *s; s++, x += scale << 2) {
        int c = *s, row;
        uint16_t bits;

        if (c >= 'a' && c <= 'z')
            c -= 'a' - 'A';
        if (c < 32 || c > 'Z')
            continue;
        bits = font[c - 32];
        for (row = 0; row < 5; row++) {
            int r   = (bits >> (12 - (row << 1) - row)) & 7;
            int ry  = y + rc_imul(row, scale);
            int col = 0;

            while (col < 3) {
                int start;

                if (!(r & (4 >> col))) {
                    col++;
                    continue;
                }
                start = col;
                while (col < 3 && (r & (4 >> col)))
                    col++;
                draw_rect(x + rc_imul(start, scale), ry,
                          x + rc_imul(col, scale), ry + scale, color);
            }
        }
    }
}

/* Text centred on the screen with a dark box behind it. */
static void draw_banner(int y, int scale, const char *s, uint16_t color)
{
    int w = text_width(s, scale);
    int x = CX - (w >> 1);

    draw_rect(x - scale - 2, y - scale - 2, x + w + scale + 2,
              y + rc_imul(5, scale) + scale + 2, RGB(16, 16, 20));
    draw_text(x, y, scale, s, color);
}

/* Unsigned decimal without division: repeated subtraction of powers of 10. */
static void fmt_uint(char *buf, uint32_t v, int min_digits)
{
    static const uint32_t pow10[6] = { 100000, 10000, 1000, 100, 10, 1 };
    int i, started = 0, n = 0;

    for (i = 0; i < 6; i++) {
        char d = '0';

        while (v >= pow10[i]) {
            v -= pow10[i];
            d++;
        }
        if (d != '0' || started || 6 - i <= min_digits) {
            buf[n++] = d;
            started = 1;
        }
    }
    buf[n] = 0;
}

/* ==========================================================================
 *  Sprites (guards, pickups): pixel art from art.h, 32 texels = 1 cell tall
 * ========================================================================*/
typedef struct {
    int32_t depth;          /* perpendicular distance, Q16.16 */
    int     sx;             /* screen x of the centre line   */
    int     floor_y;        /* screen y of the floor under it */
    int     h;              /* pixels per cell at this depth  */
} proj_t;

static rc_col_t cols[RC_COLS];

static int project(const game_t *g, int32_t x, int32_t y, proj_t *p)
{
    int32_t c  = rc_cos(g->cam.angle), s = rc_sin(g->cam.angle);
    int32_t rx = x - g->cam.x, ry = y - g->cam.y;
    int32_t lat, t, h;

    p->depth = rc_mul_fix(rx, c) + rc_mul_fix(ry, s);
    if (p->depth < 0x3000)                      /* behind or inside the camera */
        return 0;
    lat = rc_mul_fix(ry, c) - rc_mul_fix(rx, s);
    t   = rc_mul_fix(lat, (int32_t)rc_recip((uint32_t)p->depth));
    if (t > 0x1C000 || t < -0x1C000)            /* well outside the view */
        return 0;

    /* Rays are one angle unit apart and 2 pixels wide (raycast.h), so the
     * sprite's angle off-centre in units, times 2, is its screen offset. */
    p->sx = CX + (rc_atan_q8(t) >> 7);
    h = rc_imul((int32_t)rc_recip((uint32_t)p->depth), RC_WALL_SCALE) >> 16;
    if (h > 2000)
        h = 2000;
    p->h = h;
    p->floor_y = RC_HORIZON + (h >> 1);
    return 1;
}

/* One sprite rectangle, drawn only over the ray columns where the sprite is
 * nearer than the wall (one GPU rectangle per visible run of columns). */
static void sprite_rect(int32_t depth, int x0, int y0, int x1, int y1, uint16_t color)
{
    int ci, ce, run = -1;

    if (x0 < 0) x0 = 0;
    if (x1 > RC_SCREEN_W) x1 = RC_SCREEN_W;
    if (y1 > HUD_Y) y1 = HUD_Y;
    if (x1 <= x0 || y1 <= y0)
        return;

    ce = (x1 - 1) >> 1;
    for (ci = x0 >> 1; ci <= ce; ci++) {
        int vis = depth < cols[ci].dist;

        if (vis && run < 0)
            run = ci;
        else if (!vis && run >= 0) {
            draw_rect((run << 1) > x0 ? (run << 1) : x0, y0, ci << 1, y1, color);
            run = -1;
        }
    }
    if (run >= 0)
        draw_rect((run << 1) > x0 ? (run << 1) : x0, y0, x1, y1, color);
}

/* Draw a sprite standing on the floor at p.  yscale_q8 (256 = upright)
 * squashes it towards the floor; hit tints skin and cloth. */
static void draw_sprite(const proj_t *p, const sprite_t *s, int yscale_q8, int hit)
{
    int light = 8 - light_step(p->depth);
    int hs    = (p->h * yscale_q8) >> 8;        /* pixels for 32 texel rows */
    int top   = p->floor_y - hs;
    int half  = s->w >> 1;
    int cx;

    for (cx = 0; cx < s->w; cx++) {
        const spr_col_t *c = &s->cols[cx];
        int x0 = p->sx + (((cx - half) * p->h) >> 5);
        int x1 = p->sx + (((cx - half + 1) * p->h) >> 5);
        int k;

        if (x1 <= x0 || x1 <= 0 || x0 >= RC_SCREEN_W || c->n == 0)
            continue;
        for (k = 0; k < c->n; k++) {
            int y0 = top + ((c->y0[k] * hs) >> 5);
            int y1 = top + ((c->y1[k] * hs) >> 5);
            int ci = c->color[k];

            if (y1 <= y0)
                continue;
            if (hit && (ci == SC_SKIN || ci == SC_UNIFORM || ci == SC_UNIFORM_SH))
                ci = SC_HIT;
            sprite_rect(p->depth, x0, y0, x1, y1,
                        (ci == SC_FLASH || ci == SC_FLASH_HOT) ? spr_pal[ci]
                                                               : scale565(spr_pal[ci], light));
        }
    }
}

static void draw_guard(const game_t *g, const enemy_t *e, int idx, const proj_t *p)
{
    if (e->state == ES_DEAD) {
        draw_sprite(p, &sprites[SPR_CORPSE], 256, 0);
        return;
    }
    if (e->state == ES_DYING) {
        /* fold down to the floor: height shrinks with the timer */
        int f = e->timer * 11;                  /* 24 ticks -> 264 ~ 256 */

        if (f > 256) f = 256;
        if (f < 60) {
            draw_sprite(p, &sprites[SPR_CORPSE], 256, 0);
            return;
        }
        draw_sprite(p, &sprites[SPR_GUARD], f, 1);
        return;
    }

    /* walking: alternate the standing and the stride pose */
    {
        int stride = e->state == ES_CHASE && (((g->ticks >> 3) + (uint32_t)idx) & 1);

        draw_sprite(p, &sprites[stride ? SPR_GUARD_STRIDE : SPR_GUARD], 256,
                    e->hit_flash != 0);
    }
    if (e->state == ES_AIM || e->fire_flash)
        draw_sprite(p, &sprites[SPR_AIM], 256, 0);
    if (e->fire_flash)
        draw_sprite(p, &sprites[SPR_FLASH], 256, 0);
}

typedef struct {
    proj_t  p;
    uint8_t kind;           /* 0 = guard, 1 = item */
    uint8_t idx;
} sprite_ref_t;

static void draw_sprites(const game_t *g)
{
    sprite_ref_t list[G_MAX_ENEMIES + G_MAX_ITEMS];
    int n = 0, i, j;

    for (i = 0; i < g->n_enemies; i++)
        if (project(g, g->enemies[i].x, g->enemies[i].y, &list[n].p)) {
            list[n].kind = 0;
            list[n].idx  = (uint8_t)i;
            n++;
        }
    for (i = 0; i < g->n_items; i++)
        if (g->items[i].type != IT_NONE &&
            project(g, g->items[i].x, g->items[i].y, &list[n].p)) {
            list[n].kind = 1;
            list[n].idx  = (uint8_t)i;
            n++;
        }

    /* far to near (insertion sort; a few dozen entries at most) */
    for (i = 1; i < n; i++) {
        sprite_ref_t t = list[i];

        for (j = i - 1; j >= 0 && list[j].p.depth < t.p.depth; j--)
            list[j + 1] = list[j];
        list[j + 1] = t;
    }

    for (i = 0; i < n; i++) {
        if (list[i].kind == 0)
            draw_guard(g, &g->enemies[list[i].idx], list[i].idx, &list[i].p);
        else
            draw_sprite(&list[i].p, &sprites[g->items[list[i].idx].type == IT_HEALTH
                                             ? SPR_KIT : SPR_AMMO], 256, 0);
    }
}

/* ==========================================================================
 *  World: textured walls
 * ========================================================================*/
/* What one wall column will draw.  Two neighbouring columns with the same
 * key draw identical rectangles, so they are drawn once, twice as wide: on a
 * flat stretch of wall this removes most of the rectangles (the cost of a
 * frame is mostly the CPU issuing rectangles). */
typedef struct {
    int     x0, x1;          /* pixel span so far */
    int     tile, side, light, h, ytop, top, bot;
    uint8_t sig;             /* texture column signature, 0xFF = flat */
} wall_span_t;

static void flush_span(const wall_span_t *s)
{
    const tex_col_t *tc;
    int k;

    if (s->x1 <= s->x0)
        return;
    if (s->sig == 0xFF) {
        draw_rect(s->x0, s->top, s->x1, s->bot + 1, avg_shade[s->tile][s->side][s->light]);
        return;
    }
    tc = &tex_cols[s->tile][s->sig];
    for (k = 0; k < tc->n; k++) {
        int r1 = (k + 1 < tc->n) ? tc->start[k + 1] : TEX_SIZE;
        int y0 = s->ytop + ((tc->start[k] * s->h) >> 6);
        int y1 = s->ytop + ((r1 * s->h) >> 6);

        if (y1 <= 0 || y0 >= HUD_Y)
            continue;
        draw_rect(s->x0, y0, s->x1, y1 > HUD_Y ? HUD_Y : y1,
                  tex_shade[s->tile][tc->color[k]][s->side][s->light]);
    }
}

static void draw_world(const game_t *g)
{
    wall_span_t span = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
    int i;

    rc_cast(g_world, &g->cam, cols, RC_COLS);
    draw_clear(C_FLOOR);
    draw_rect(0, 0, RC_SCREEN_W, RC_HORIZON, C_CEILING);

    for (i = 0; i < RC_COLS; i++) {
        const rc_col_t *c = &cols[i];
        wall_span_t n;

        if (c->tile == 0) {
            flush_span(&span);
            span.x0 = span.x1 = 0;
            continue;
        }
        n.x0    = i << 1;
        n.x1    = n.x0 + 2;
        n.tile  = c->tile > 8u ? 8 : c->tile;
        n.side  = c->side;
        n.light = light_step(c->dist);
        n.h     = c->h;
        n.ytop  = c->ytop;
        n.top   = c->top;
        n.bot   = c->bot;
        n.sig   = (c->h < TEX_MIN_H) ? 0xFF : tex_sig[n.tile][c->tex_x];

        if (span.x1 == n.x0 && span.tile == n.tile && span.side == n.side &&
            span.light == n.light && span.sig == n.sig &&
            (n.sig == 0xFF ? (span.top == n.top && span.bot == n.bot)
                           : (span.h == n.h && span.ytop == n.ytop))) {
            span.x1 = n.x1;                     /* same rectangles: widen */
            continue;
        }
        flush_span(&span);
        span = n;
    }
    flush_span(&span);
}

/* ==========================================================================
 *  First-person gun (pixel art, 3x scale)
 * ========================================================================*/
#define GUN_SCALE 3

static int same_col(const spr_col_t *a, const spr_col_t *b)
{
    int k;

    if (a->n != b->n)
        return 0;
    for (k = 0; k < a->n; k++)
        if (a->y0[k] != b->y0[k] || a->y1[k] != b->y1[k] || a->color[k] != b->color[k])
            return 0;
    return 1;
}

static void draw_gun(const game_t *g)
{
    const sprite_t *s = &sprites[SPR_GUN];
    int bx = 0, by = 0, kick = 0, gx, gy, cx, k;

    if (g->moving) {
        bx = rc_imul(rc_sin(g->bob_phase), 6) >> 16;
        by = rc_imul(rc_cos(g->bob_phase << 1), 4) >> 16;
        by = by < 0 ? -by : by;
    }
    if (g->gun_frame > P_GUN_TICKS - 4)
        kick = 10;
    else if (g->gun_frame > P_GUN_TICKS - 7)
        kick = 4;

    gx = CX - ((s->w * GUN_SCALE) >> 1) + bx;               /* left edge */
    gy = HUD_Y - SPR_ROWS * GUN_SCALE + 4 + by + kick;      /* top edge  */

    /* muzzle flash above the barrel tip (texel column 15, row 0) */
    if (g->gun_frame > P_GUN_TICKS - 3) {
        int tx = gx + 15 * GUN_SCALE + 1, ty = gy;

        draw_tri(tx, ty - 34, tx - 13, ty + 2, tx + 13, ty + 2, spr_pal[SC_FLASH]);
        draw_tri(tx - 22, ty - 18, tx + 22, ty - 18, tx, ty + 4, spr_pal[SC_FLASH]);
        draw_rect(tx - 5, ty - 16, tx + 5, ty - 2, spr_pal[SC_FLASH_HOT]);
    }

    for (cx = 0; cx < s->w; ) {
        const spr_col_t *c = &s->cols[cx];
        int w = 1, x0 = gx + cx * GUN_SCALE;

        /* neighbouring columns with identical runs become one wider rectangle */
        while (cx + w < s->w && same_col(c, &s->cols[cx + w]))
            w++;
        for (k = 0; k < c->n; k++) {
            int y1 = gy + c->y1[k] * GUN_SCALE;

            draw_rect(x0, gy + c->y0[k] * GUN_SCALE, x0 + w * GUN_SCALE,
                      y1 > HUD_Y ? HUD_Y : y1, spr_pal[c->color[k]]);
        }
        cx += w;
    }
}

/* ==========================================================================
 *  Status bar and messages
 * ========================================================================*/
#define C_HUD      RGB( 26,  30,  42)
#define C_HUD_LINE RGB( 84,  94, 118)
#define C_TEXT     RGB(236, 236, 236)
#define C_WARN     RGB(255,  70,  60)
#define C_GOLD     RGB(255, 210,  70)

static void draw_border(int t, uint16_t c)
{
    draw_rect(0, 0, RC_SCREEN_W, t, c);
    draw_rect(0, HUD_Y - t, RC_SCREEN_W, HUD_Y, c);
    draw_rect(0, t, t, HUD_Y - t, c);
    draw_rect(RC_SCREEN_W - t, t, RC_SCREEN_W, HUD_Y - t, c);
}

static void draw_hud(const game_t *g)
{
    char buf[12];
    int  n;

    draw_rect(0, HUD_Y, RC_SCREEN_W, RC_SCREEN_H, C_HUD);
    draw_rect(0, HUD_Y, RC_SCREEN_W, HUD_Y + 2, C_HUD_LINE);

    /* health: red cross + number */
    draw_rect(6, 217, 26, 237, spr_pal[SC_KIT]);
    draw_rect(13, 219, 19, 235, spr_pal[SC_CROSS]);
    draw_rect(8, 224, 24, 230, spr_pal[SC_CROSS]);
    fmt_uint(buf, (uint32_t)(g->health > 0 ? g->health : 0), 1);
    draw_text(32, 219, 3, buf, (g->health < 30) ? C_WARN : C_TEXT);

    /* ammo: three cartridges + number */
    draw_rect(96, 222, 100, 236, spr_pal[SC_BUCKLE]);
    draw_rect(103, 222, 107, 236, spr_pal[SC_BUCKLE]);
    draw_rect(110, 222, 114, 236, spr_pal[SC_BUCKLE]);
    draw_rect(96, 219, 114, 222, RGB(150, 110, 50));
    fmt_uint(buf, (uint32_t)g->ammo, 1);
    draw_text(120, 219, 3, buf, (g->ammo == 0) ? C_WARN : C_TEXT);

    /* kills: n/N */
    fmt_uint(buf, g->kills, 1);
    n = text_len(buf);
    buf[n] = '/';
    fmt_uint(buf + n + 1, g->total, 1);
    draw_text(180, 222, 2, "K", C_GOLD);
    draw_text(192, 219, 3, buf, C_TEXT);

    /* score, right aligned */
    fmt_uint(buf, (uint32_t)g->score, 1);
    draw_text(314 - text_width(buf, 2), 222, 2, buf, C_GOLD);
}

void render_frame(const game_t *g)
{
    draw_world(g);
    draw_sprites(g);

    if (g->state != GS_DEAD) {
        draw_gun(g);
        /* crosshair */
        draw_rect(CX - 5, RC_HORIZON - 1, CX - 2, RC_HORIZON + 1, C_TEXT);
        draw_rect(CX + 2, RC_HORIZON - 1, CX + 5, RC_HORIZON + 1, C_TEXT);
        draw_rect(CX - 1, RC_HORIZON - 5, CX + 1, RC_HORIZON - 2, C_TEXT);
        draw_rect(CX - 1, RC_HORIZON + 2, CX + 1, RC_HORIZON + 5, C_TEXT);
    }

    if (g->hurt_timer)
        draw_border(2 + (g->hurt_timer >> 1), C_WARN);
    else if (g->pickup_timer)
        draw_border(3, C_GOLD);

    draw_hud(g);

    if (g->state == GS_PLAY) {
        if (g->msg_timer)
            draw_banner(34, 2, "SHOOT ALL THE GUARDS", C_TEXT);
        if (g->empty_click)
            draw_banner(150, 2, "NO AMMO", C_WARN);
    } else if (g->state == GS_DEAD) {
        draw_border(10, RGB(150, 0, 0));
        draw_banner(60, 5, "YOU DIED", C_WARN);
        if (g->state_timer > G_TICK_HZ && ((g->state_timer >> 4) & 1))
            draw_banner(130, 2, "PRESS FIRE", C_TEXT);
    } else {
        char line[20] = "SCORE ";

        fmt_uint(line + 6, (uint32_t)g->score, 1);
        draw_banner(50, 4, "LEVEL CLEAR", C_GOLD);
        draw_banner(100, 2, line, C_TEXT);
        if (g->state_timer > G_TICK_HZ && ((g->state_timer >> 4) & 1))
            draw_banner(140, 2, "PRESS FIRE", C_TEXT);
    }
}
