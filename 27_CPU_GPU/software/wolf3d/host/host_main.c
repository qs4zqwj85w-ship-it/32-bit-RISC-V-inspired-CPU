/* ===========================================================================
 *  host_main.c -- PC test for the wolf3d game (not part of the board image)
 * ---------------------------------------------------------------------------
 *  Compiles the real game.c, input.c, render.c and raycast.c with the PC
 *  compiler, draws through host_draw.c, and:
 *    1. checks the level data (every guard and pickup on an open cell),
 *    2. checks the input protocol parser (packets, resync, time, keyboard),
 *    3. renders scripted screenshots of every guard state, pickups, the gun,
 *       the status bar and the end screens,
 *    4. plays the whole level with an autopilot (path finding + aiming) until
 *       every guard is dead, saving screenshots on the way,
 *    5. lets the guards play against the autopilot for real (no god mode),
 *    6. fuzzes the game and renderer with random input, checking invariants.
 *  Exit status 0 only if every check passes.
 *
 *  Usage: wolf3d_host OUTDIR
 * ==========================================================================*/
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../game.h"
#include "../input.h"
#include "../render.h"

extern uint16_t host_fb[240][320];
extern long host_words, host_cmds;
int host_save_png(const char *path);

static const char *outdir;
static int failures, checks;

#define CHECK(cond, ...) do {                                   \
        checks++;                                               \
        if (!(cond)) {                                          \
            failures++;                                         \
            printf("  FAIL %s:%d: ", __FILE__, __LINE__);       \
            printf(__VA_ARGS__);                                \
            printf("\n");                                       \
        }                                                       \
    } while (0)

static long frame_words_max, frame_words_sum, frames_drawn;

static void draw(const game_t *g)
{
    host_words = host_cmds = 0;
    render_frame(g);
    host_words += 3;                     /* WAIT_VBLANK + SWAP + slack */
    if (host_words > frame_words_max)
        frame_words_max = host_words;
    frame_words_sum += host_words;
    frames_drawn++;
}

static void shot(const game_t *g, const char *name)
{
    char path[512];

    draw(g);
    snprintf(path, sizeof path, "%s/%s.png", outdir, name);
    host_save_png(path);
}

static double fx(int32_t v) { return v / 65536.0; }

static int wall(int cx, int cy) { return rc_cell_at(g_world, cx, cy) != 0; }

/* ---- 1. level data ------------------------------------------------------ */
static void test_level(void)
{
    game_t g;
    int i;

    memset(&g, 0, sizeof g);
    game_reset(&g);
    printf("level: %d guards, %d pickups\n", g.n_enemies, g.n_items);
    CHECK(!rc_blocked(g_world, g.cam.x, g.cam.y, RC_PLAYER_RADIUS), "spawn blocked");
    for (i = 0; i < g.n_enemies; i++)
        CHECK(!rc_blocked(g_world, g.enemies[i].x, g.enemies[i].y, 0x3000),
              "guard %d at (%.1f, %.1f) is in a wall", i,
              fx(g.enemies[i].x), fx(g.enemies[i].y));
    for (i = 0; i < g.n_items; i++)
        CHECK(!wall(g.items[i].x >> 16, g.items[i].y >> 16),
              "item %d in a wall", i);
}

/* ---- 2. input protocol -------------------------------------------------- */
static void feed(in_state_t *s, const uint8_t *b, int n)
{
    while (n--)
        in_byte(s, *b++);
}

static void test_input(void)
{
    in_state_t s;
    g_input_t in;
    int t;

    in_init(&s);
    CHECK(in_frame_ticks(&s) == IN_FALLBACK_TICKS, "no bridge: fallback ticks");

    { const uint8_t p[] = { 0xFF, 10, 127, 127, 127, 0 }; feed(&s, p, 6); }
    t = in_frame_ticks(&s);
    CHECK(t == 0, "first packet only sets the clock (got %d)", t);
    { const uint8_t p[] = { 0xFF, 13, 254, 0, 200, BTN_FIRE }; feed(&s, p, 6); }
    t = in_frame_ticks(&s);
    CHECK(t == 3, "3 ticks between packets (got %d)", t);
    in_tick(&s, &in);
    CHECK(in.fwd == 127 && in.strafe == -127 && in.turn == 73 && in.buttons == BTN_FIRE,
          "axes decoded (%d %d %d %d)", in.fwd, in.strafe, in.turn, in.buttons);

    /* a broken packet followed by a good one: resync on 0xFF */
    { const uint8_t p[] = { 0xFF, 14, 127, 0xFF, 15, 127, 127, 127, 0 }; feed(&s, p, 9); }
    t = in_frame_ticks(&s);
    CHECK(t == 2, "resync after a lost byte (got %d ticks)", t);
    in_tick(&s, &in);
    CHECK(in.fwd == 0 && in.buttons == 0, "state from the good packet");

    /* clock wrap 253 -> 2 is 4 ticks */
    { const uint8_t p[] = { 0xFF, 253, 127, 127, 127, 0, 0xFF, 2, 127, 127, 127, 0 };
      feed(&s, p, 12); }
    t = in_frame_ticks(&s);
    CHECK(t == 5, "jump to 253 counts as 1 tick (gap > 60), then wrap 253 -> 2 is 4 (got %d)", t);

    /* long gap is capped */
    { const uint8_t p[] = { 0xFF, 40, 127, 127, 127, 0 }; feed(&s, p, 6); }
    t = in_frame_ticks(&s);
    CHECK(t == 8, "frame advance capped at %d (got %d)", IN_MAX_TICKS, t);

    /* keyboard between packets */
    in_byte(&s, 'w');
    in_tick(&s, &in);
    CHECK(in.fwd == 127, "keyboard w walks");
    in_byte(&s, ' ');
    in_tick(&s, &in);
    CHECK(in.buttons & BTN_FIRE, "keyboard space fires");

    /* bridge goes quiet: back to fallback, controller state dropped */
    for (t = 0; t < IN_BRIDGE_TIMEOUT + 1; t++)
        (void)in_frame_ticks(&s);
    CHECK(in_frame_ticks(&s) == IN_FALLBACK_TICKS, "timeout returns to fallback");
    in_tick(&s, &in);
    CHECK(in.turn == 0, "stale controller state cleared");
}

/* ---- 3. scripted screenshots -------------------------------------------- */
static void face(game_t *g, double x, double y)
{
    double a = atan2(y - fx(g->cam.y), x - fx(g->cam.x));
    int u = (int)lround(a * 1024.0 / (2 * M_PI)) & 1023;

    g->angle_q8 = u << 8;
    g->cam.angle = (uint16_t)u;
}

static void place(game_t *g, double x, double y)
{
    g->cam.x = (int32_t)(x * 65536);
    g->cam.y = (int32_t)(y * 65536);
}

static void test_screens(void)
{
    static game_t g;
    g_input_t idle = { 0, 0, 0, 0 };
    enemy_t *e;
    int i;

    memset(&g, 0, sizeof g);
    game_reset(&g);
    shot(&g, "01_start");

    /* guard 0 stands at (9.5, 2.5) in a corridor; stand 2.2 cells away */
    g.msg_timer = 0;
    e = &g.enemies[0];
    place(&g, 7.3, 2.5);
    face(&g, 9.5, 2.5);
    shot(&g, "02_guard_idle");

    e->state = ES_AIM; e->timer = 10;
    shot(&g, "03_guard_aiming");
    e->fire_flash = 4;
    shot(&g, "04_guard_firing");
    e->fire_flash = 0;
    g.hurt_timer = 12;
    shot(&g, "05_player_hurt");
    g.hurt_timer = 0;

    /* shoot it: the hitscan must find it */
    e->state = ES_CHASE; e->cooldown = 500;
    {
        g_input_t f = { 0, 0, 0, BTN_FIRE };
        int hp = e->hp;

        g.prev_buttons = 0;
        game_tick(&g, &f);
        CHECK(e->hp < hp, "a shot straight at a guard hits it");
        CHECK(g.ammo == P_START_AMMO - 1, "a shot uses one bullet");
        shot(&g, "06_shoot_hit");
        for (i = 0; i < 40 && e->state < ES_DYING; i++)
            game_tick(&g, &f);
        CHECK(e->state >= ES_DYING, "held fire kills the guard");
    }
    for (i = 0; i < 6; i++)
        game_tick(&g, &idle);
    shot(&g, "07_guard_dying");
    for (i = 0; i < 40; i++)
        game_tick(&g, &idle);
    CHECK(e->state == ES_DEAD, "dying guard ends as a corpse");
    shot(&g, "08_corpse_and_dropped_ammo");

    /* across the open room towards guard 1 at (13.5, 4.5) */
    place(&g, 10.5, 3.5);
    face(&g, 13.5, 4.5);
    shot(&g, "09_view_east");

    /* standing still in front of a guard must get the player shot */
    memset(&g, 0, sizeof g);
    game_reset(&g);
    place(&g, 7.3, 2.5);
    face(&g, 9.5, 2.5);
    for (i = 0; i < 10 * G_TICK_HZ && g.state == GS_PLAY; i++)
        game_tick(&g, &idle);
    printf("  standing still 10 s in front of a guard: health %d\n", g.health);
    CHECK(g.health < 70, "guards shoot a player who stands still (health %d)", g.health);

    /* pickups up close */
    memset(&g, 0, sizeof g);
    game_reset(&g);
    g.msg_timer = 0;
    place(&g, 3.5, 6.5);
    face(&g, 5.5, 6.5);
    shot(&g, "10_ammo_pickup");
    place(&g, 8.5, 1.5);
    face(&g, 10.5, 1.5);
    shot(&g, "11_health_pickup");

    /* walking into the health kit at full health leaves it, hurt picks it up */
    {
        g_input_t w = { 127, 0, 0, 0 };
        int before = g.n_items, left = 0, k;

        g.health = 60;
        for (k = 0; k < 60; k++)
            game_tick(&g, &w);
        for (k = 0; k < g.n_items; k++)
            if (g.items[k].type == IT_HEALTH && g.items[k].x >> 16 == 10 && g.items[k].y >> 16 == 1)
                left = 1;
        CHECK(!left && g.health == 85, "health kit picked up (+25 -> %d)", g.health);
        (void)before;
    }

    /* empty gun */
    g.ammo = 0;
    {
        g_input_t f = { 0, 0, 0, BTN_FIRE };

        g.prev_buttons = 0;
        game_tick(&g, &f);
        CHECK(g.empty_click > 0 && g.ammo == 0, "fire with no ammo only clicks");
        shot(&g, "12_no_ammo");
    }

    /* death and victory screens */
    g.state = GS_DEAD; g.health = 0; g.state_timer = 80;
    shot(&g, "13_you_died");
    {
        g_input_t f = { 0, 0, 0, BTN_FIRE };

        g.prev_buttons = 0;
        game_tick(&g, &f);
        CHECK(g.state == GS_PLAY && g.health == P_MAX_HEALTH, "fire restarts after death");
    }
    g.state = GS_WON; g.kills = g.total; g.score = 1234; g.state_timer = 80;
    shot(&g, "14_level_clear");
}

/* ---- 4/5. autopilot ----------------------------------------------------- */
/* Next cell (centre) on the shortest 4-way path from the player to (tx, ty). */
static int path_next(const game_t *g, int tx, int ty, double *nx, double *ny)
{
    int prev[RC_MAP_H][RC_MAP_W];
    int qx[RC_MAP_W * RC_MAP_H], qy[RC_MAP_W * RC_MAP_H];
    int head = 0, tail = 0, sx = g->cam.x >> 16, sy = g->cam.y >> 16, x, y, k;
    static const int dx[4] = { 1, -1, 0, 0 }, dy[4] = { 0, 0, 1, -1 };

    for (y = 0; y < RC_MAP_H; y++)
        for (x = 0; x < RC_MAP_W; x++)
            prev[y][x] = -1;
    prev[sy][sx] = sy * RC_MAP_W + sx;
    qx[tail] = sx; qy[tail++] = sy;
    while (head < tail) {
        x = qx[head]; y = qy[head++];
        if (x == tx && y == ty)
            break;
        for (k = 0; k < 4; k++) {
            int ax = x + dx[k], ay = y + dy[k];

            if (wall(ax, ay) || prev[ay][ax] >= 0)
                continue;
            prev[ay][ax] = y * RC_MAP_W + x;
            qx[tail] = ax; qy[tail++] = ay;
        }
    }
    if (prev[ty][tx] < 0)
        return 0;
    x = tx; y = ty;
    while (prev[y][x] != sy * RC_MAP_W + sx && !(x == sx && y == sy)) {
        int p = prev[y][x];

        x = p % RC_MAP_W;
        y = p / RC_MAP_W;
    }
    *nx = x + 0.5;
    *ny = y + 0.5;
    return 1;
}

static int angle_diff(const game_t *g, double x, double y)
{
    double a = atan2(y - fx(g->cam.y), x - fx(g->cam.x));
    int want = (int)lround(a * 1024.0 / (2 * M_PI));
    int d = (want - (int)g->cam.angle) & 1023;

    return d >= 512 ? d - 1024 : d;
}

static g_input_t autopilot(const game_t *g)
{
    g_input_t in = { 0, 0, 0, 0 };
    const enemy_t *t = NULL;
    double best = 1e9, nx, ny;
    int i, d;

    for (i = 0; i < g->n_enemies; i++) {
        const enemy_t *e = &g->enemies[i];
        double dd = hypot(fx(e->x - g->cam.x), fx(e->y - g->cam.y));

        if (e->state >= ES_DYING)
            continue;
        if (rc_line_clear(g_world, g->cam.x, g->cam.y, e->x, e->y))
            dd -= 100;                       /* prefer one we can see */
        if (dd < best) { best = dd; t = e; }
    }
    if (!t)
        return in;

    if (rc_line_clear(g_world, g->cam.x, g->cam.y, t->x, t->y) && best < -91) {
        d = angle_diff(g, fx(t->x), fx(t->y));
        in.turn = (int8_t)(d > 12 ? 127 : d < -12 ? -127 : d * 10);
        if (abs(d) <= 4)
            in.buttons |= BTN_FIRE;
        if (best + 100 > 3.0)
            in.fwd = 40;
        return in;
    }
    if (path_next(g, t->x >> 16, t->y >> 16, &nx, &ny)) {
        d = angle_diff(g, nx, ny);
        in.turn = (int8_t)(d > 12 ? 127 : d < -12 ? -127 : d * 10);
        in.fwd = (abs(d) < 60) ? 127 : 0;
    }
    return in;
}

static void check_invariants(const game_t *g, long tick)
{
    int i;

    CHECK(!rc_blocked(g_world, g->cam.x, g->cam.y, RC_PLAYER_RADIUS - 1),
          "tick %ld: player inside a wall at (%.2f, %.2f)", tick, fx(g->cam.x), fx(g->cam.y));
    CHECK(g->health >= 0 && g->health <= P_MAX_HEALTH, "tick %ld: health %d", tick, g->health);
    CHECK(g->ammo >= 0 && g->ammo <= P_MAX_AMMO, "tick %ld: ammo %d", tick, g->ammo);
    for (i = 0; i < g->n_enemies; i++)
        CHECK(!wall(g->enemies[i].x >> 16, g->enemies[i].y >> 16),
              "tick %ld: guard %d inside a wall", tick, i);
}

static void play_level(int god, const char *tag)
{
    static game_t g;
    long tick, limit = 60L * 60 * 10;
    int shots = 0, last_kills = 0;
    char name[64];

    memset(&g, 0, sizeof g);
    g.god = (uint8_t)god;
    g.rng = god ? 0x1234567u : 0x7654321u;
    game_reset(&g);

    for (tick = 0; tick < limit && g.state == GS_PLAY; tick++) {
        g_input_t in = autopilot(&g);

        game_tick(&g, &in);
        if ((tick & 3) == 0) {
            check_invariants(&g, tick);
            draw(&g);
        }
        if (g.kills != last_kills) {
            printf("  %s: kill %d at %.1f s, health %d, ammo %d\n", tag, g.kills,
                   tick / 60.0, g.health, g.ammo);
            last_kills = g.kills;
            if (shots < 4) {
                snprintf(name, sizeof name, "%s_kill%d", tag, g.kills);
                shot(&g, name);
                shots++;
            }
        }
    }
    printf("  %s: ended %s after %.1f s: kills %d/%d, health %d, ammo %d, score %d\n",
           tag, g.state == GS_WON ? "LEVEL CLEAR" : g.state == GS_DEAD ? "DEAD" : "TIME UP",
           tick / 60.0, g.kills, g.total, g.health, g.ammo, (int)g.score);
    snprintf(name, sizeof name, "%s_end", tag);
    g.state_timer = 80;
    shot(&g, name);
    if (god)
        CHECK(g.state == GS_WON, "autopilot clears the level in god mode");
    else
        CHECK(g.state != GS_PLAY, "a real game ends (win or death) within 10 minutes");
}

/* ---- 6. fuzz ------------------------------------------------------------ */
static void fuzz(void)
{
    static game_t g;
    long tick;
    unsigned s = 99;

    memset(&g, 0, sizeof g);
    game_reset(&g);
    for (tick = 0; tick < 300000; tick++) {
        g_input_t in;

        s = s * 1103515245u + 12345u;
        in.fwd = (int8_t)((int)((s >> 8) % 255) - 127);
        in.strafe = (int8_t)((int)((s >> 12) % 255) - 127);
        in.turn = (int8_t)((int)((s >> 16) % 255) - 127);
        in.buttons = (uint8_t)((s >> 24) & 7);
        game_tick(&g, &in);
        if ((tick % 37) == 0) {
            check_invariants(&g, tick);
            draw(&g);
        }
        if (failures > 20)
            break;
    }
    printf("fuzz: 300000 random ticks, %ld frames drawn\n", frames_drawn);
}

int main(int argc, char **argv)
{
    outdir = argc > 1 ? argv[1] : ".";
    render_init();
    {
        extern int render_art_errors;

        CHECK(render_art_errors == 0, "%d malformed art rows (art.c)", render_art_errors);
    }

    printf("--- level data ---\n");
    test_level();
    printf("--- input protocol ---\n");
    test_input();
    printf("--- screenshots ---\n");
    test_screens();
    printf("--- autopilot, god mode ---\n");
    frame_words_max = frame_words_sum = frames_drawn = 0;
    play_level(1, "god");
    printf("  GPU words per frame: max %ld, mean %ld (FIFO holds 512)\n",
           frame_words_max, frames_drawn ? frame_words_sum / frames_drawn : 0);
    printf("--- autopilot vs guards ---\n");
    play_level(0, "real");
    printf("--- fuzz ---\n");
    fuzz();

    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
