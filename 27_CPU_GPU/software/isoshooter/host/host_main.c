/* ===========================================================================
 *  host_main.c -- PC test for ISO SIEGE (not part of the board image)
 *    1. level data            2. input protocol
 *    3. sticks move/aim in screen directions
 *    4. scripted screenshots  5. autopilot, god mode: waves must progress
 *    6. autopilot for real    7. random-input fuzz with invariants
 *  Usage: iso_host OUTDIR      Exit status 0 only if every check passes.
 * ==========================================================================*/
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../game.h"
#include "../input.h"
#include "../render.h"

extern long host_words, host_cmds;
int host_save_png(const char *path);

static const char *outdir;
static int failures, checks;
static long words_max, words_sum, frames;

#define CHECK(cond, ...) do {                                   \
        checks++;                                               \
        if (!(cond)) {                                          \
            failures++;                                         \
            printf("  FAIL line %d: ", __LINE__);               \
            printf(__VA_ARGS__);                                \
            printf("\n");                                       \
        }                                                       \
    } while (0)

static double fx(int32_t v) { return v / 65536.0; }

static void draw(const game_t *g)
{
    host_words = host_cmds = 0;
    render_frame(g);
    host_words += 3;
    if (host_words > words_max)
        words_max = host_words;
    words_sum += host_words;
    frames++;
}

static void shot(const game_t *g, const char *name)
{
    char path[512];

    draw(g);
    snprintf(path, sizeof path, "%s/%s.png", outdir, name);
    host_save_png(path);
}

/* ---- 1 ---- */
static void test_level(void)
{
    int y, pads = 0, x;
    static game_t g;

    for (y = 0; y < MAP_H; y++) {
        CHECK((int)strlen(g_map[y]) == MAP_W, "map row %d is %d wide", y, (int)strlen(g_map[y]));
        for (x = 0; x < MAP_W && g_map[y][x]; x++)
            pads += g_map[y][x] == 'S';
    }
    for (x = 0; x < MAP_W; x++)
        CHECK(g_solid(x, 0) && g_solid(x, MAP_H - 1), "border open at x %d", x);
    CHECK(pads >= 2, "spawn pads: %d", pads);
    memset(&g, 0, sizeof g);
    game_reset(&g);
    CHECK(!g_blocked(g.px, g.py, FX(0.28)), "player starts in a wall");
}

/* ---- 2 ---- */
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
    CHECK(in_frame_ticks(&s) == IN_FALLBACK_TICKS, "fallback ticks without bridge");
    { const uint8_t p[] = { 0xFF, 7, 127, 127, 127, 127, 0 }; feed(&s, p, 7); }
    CHECK(in_frame_ticks(&s) == 0, "first packet sets the clock");
    { const uint8_t p[] = { 0xFF, 9, 254, 0, 200, 60, BTN_FIRE | BTN_DASH }; feed(&s, p, 7); }
    t = in_frame_ticks(&s);
    in_tick(&s, &in);
    CHECK(t == 2, "2 ticks (got %d)", t);
    CHECK(in.mx == 127 && in.my == -127 && in.ax == 73 && in.ay == -67 &&
          in.buttons == (BTN_FIRE | BTN_DASH), "decode %d %d %d %d %d",
          in.mx, in.my, in.ax, in.ay, in.buttons);
    { const uint8_t p[] = { 0xFF, 10, 127, 0xFF, 11, 127, 127, 127, 127, 0 }; feed(&s, p, 10); }
    t = in_frame_ticks(&s);
    in_tick(&s, &in);
    CHECK(t == 2 && in.mx == 0 && in.buttons == 0, "resync after a broken packet");
    in_byte(&s, 'w');
    in_tick(&s, &in);
    CHECK(in.my == -127, "keyboard w moves up");
}

/* ---- 3 ---- */
static void test_directions(void)
{
    static game_t g;
    g_input_t up = { 0, -127, 0, 0, 0 }, right = { 127, 0, 0, 0, 0 };
    double sx0, sy0, sx1, sy1;
    int i;

    memset(&g, 0, sizeof g);
    game_reset(&g);
    g.px = FX(8.5);                         /* open floor: nothing to slide on */
    g.py = FX(20.5);
    sx0 = fx(g.px - g.py) * 16; sy0 = fx(g.px + g.py) * 8;
    for (i = 0; i < 20; i++)
        game_tick(&g, &up);
    sx1 = fx(g.px - g.py) * 16; sy1 = fx(g.px + g.py) * 8;
    CHECK(sy1 < sy0 - 10 && fabs(sx1 - sx0) < 2, "stick up moves up the screen (%.1f,%.1f -> %.1f,%.1f)",
          sx0, sy0, sx1, sy1);
    sx0 = sx1; sy0 = sy1;
    for (i = 0; i < 20; i++)
        game_tick(&g, &right);
    sx1 = fx(g.px - g.py) * 16; sy1 = fx(g.px + g.py) * 8;
    CHECK(sx1 > sx0 + 20 && fabs(sy1 - sy0) < 2, "stick right moves right on screen (%.1f,%.1f -> %.1f,%.1f)",
          sx0, sy0, sx1, sy1);
}

/* ---- autopilot ---- */
/* Centre of the next tile on the shortest 4-way path from the player to
 * (tx, ty); 0 if unreachable. */
static int path_next(const game_t *g, int tx, int ty, double *nx, double *ny)
{
    int prev[MAP_H][MAP_W], qx[MAP_W * MAP_H], qy[MAP_W * MAP_H];
    int head = 0, tail = 0, sx = g->px >> 16, sy = g->py >> 16, x, y, k;
    static const int dx[4] = { 1, -1, 0, 0 }, dy[4] = { 0, 0, 1, -1 };

    for (y = 0; y < MAP_H; y++)
        for (x = 0; x < MAP_W; x++)
            prev[y][x] = -1;
    prev[sy][sx] = sy * MAP_W + sx;
    qx[tail] = sx; qy[tail++] = sy;
    while (head < tail) {
        x = qx[head]; y = qy[head++];
        if (x == tx && y == ty)
            break;
        for (k = 0; k < 4; k++) {
            int ax = x + dx[k], ay = y + dy[k];

            if (g_solid(ax, ay) || prev[ay][ax] >= 0)
                continue;
            prev[ay][ax] = y * MAP_W + x;
            qx[tail] = ax; qy[tail++] = ay;
        }
    }
    if (prev[ty][tx] < 0 || (tx == sx && ty == sy))
        return 0;
    x = tx; y = ty;
    while (prev[y][x] != sy * MAP_W + sx) {
        int p = prev[y][x];

        x = p % MAP_W;
        y = p / MAP_W;
    }
    *nx = x + 0.5;
    *ny = y + 0.5;
    return 1;
}

static g_input_t autopilot(const game_t *g)
{
    g_input_t in = { 0, 0, 0, 0, 0 };
    const enemy_t *t = NULL;
    double best = 1e9, dx = 0, dy = 0, sx, sy, m;
    int i;

    for (i = 0; i < MAX_ENEMIES; i++) {
        const enemy_t *e = &g->enemies[i];
        double d;

        if (e->type == EN_NONE || e->spawn)
            continue;
        d = hypot(fx(e->x - g->px), fx(e->y - g->py));
        if (d < best) { best = d; t = e; }
    }
    if (g->hp < 60)
        for (i = 0; i < MAX_PICKUPS; i++)
            if (g->pickups[i].life) {
                dx = fx(g->pickups[i].x - g->px);
                dy = fx(g->pickups[i].y - g->py);
                sx = dx - dy; sy = (dx + dy) / 2; m = hypot(sx, sy) + 1e-9;
                in.mx = (int8_t)(sx / m * 127);
                in.my = (int8_t)(sy / m * 127);
            }
    if (!t)
        return in;
    dx = fx(t->x - g->px);
    dy = fx(t->y - g->py);
    sx = dx - dy; sy = (dx + dy) / 2; m = hypot(sx, sy) + 1e-9;
    if (g_line_clear(g->px, g->py, t->x, t->y)) {
        in.ax = (int8_t)(sx / m * 127);
        in.ay = (int8_t)(sy / m * 127);
    } else if (!in.mx && !in.my) {
        double nx, ny;                           /* hunt it down */

        if (path_next(g, t->x >> 16, t->y >> 16, &nx, &ny)) {
            double wx = nx - fx(g->px), wy = ny - fx(g->py);
            double qx = wx - wy, qy = (wx + wy) / 2, qm = hypot(qx, qy) + 1e-9;

            in.mx = (int8_t)(qx / qm * 127);
            in.my = (int8_t)(qy / qm * 127);
            return in;
        }
    }
    if (!in.mx && !in.my) {
        if (best < 2.5) {                       /* back away */
            in.mx = (int8_t)(-sx / m * 127);
            in.my = (int8_t)(-sy / m * 127);
            if (best < 1.2)
                in.buttons |= BTN_DASH;
        } else if (!in.ax && !in.ay) {           /* no shot: close in */
            in.mx = (int8_t)(sx / m * 110);
            in.my = (int8_t)(sy / m * 110);
        }
    }
    return in;
}

static void check_invariants(const game_t *g, long tick)
{
    int i;

    CHECK(!g_blocked(g->px, g->py, FX(0.27)), "tick %ld: player in a wall (%.2f %.2f)",
          tick, fx(g->px), fx(g->py));
    CHECK(g->hp >= 0 && g->hp <= P_MAX_HP, "tick %ld: hp %d", tick, g->hp);
    for (i = 0; i < MAX_ENEMIES; i++)
        if (g->enemies[i].type != EN_NONE)
            CHECK(!g_blocked(g->enemies[i].x, g->enemies[i].y, FX(0.27)),
                  "tick %ld: enemy %d in a wall", tick, i);
}

static void play(int god, const char *tag, long seconds)
{
    static game_t g;
    long tick;
    int shots = 0, last_wave = 0;
    char name[64];

    memset(&g, 0, sizeof g);
    g.god = (uint8_t)god;
    g.rng = god ? 1234567u : 7654321u;
    game_reset(&g);
    for (tick = 0; tick < seconds * TICK_HZ && g.state == GS_PLAY; tick++) {
        g_input_t in = autopilot(&g);

        game_tick(&g, &in);
        if ((tick & 3) == 0) {
            check_invariants(&g, tick);
            draw(&g);
        }
        if (g.wave != last_wave) {
            last_wave = g.wave;
            if (g.wave > 1)
                printf("  %s: wave %d at %.0f s, kills %u, hp %d, score %d\n", tag, g.wave,
                       tick / 60.0, (unsigned)g.kills, g.hp, (int)g.score);
        }
        if (shots < 4 && tick > 600 && (tick % 1500) == 0 && g_alive_enemies(&g) >= 3) {
            snprintf(name, sizeof name, "%s_t%ld", tag, tick / 60);
            shot(&g, name);
            shots++;
        }
    }
    printf("  %s: %s after %.0f s at wave %d, kills %u, score %d\n", tag,
           g.state == GS_OVER ? "died" : "still alive", tick / 60.0, g.wave,
           (unsigned)g.kills, (int)g.score);
    if (g.state == GS_PLAY)
        for (int k = 0; k < MAX_ENEMIES; k++)
            if (g.enemies[k].type != EN_NONE)
                printf("    left: type %d at (%.2f, %.2f) hp %d spawn %d, player (%.2f, %.2f), los %d\n",
                       g.enemies[k].type, fx(g.enemies[k].x), fx(g.enemies[k].y), g.enemies[k].hp,
                       g.enemies[k].spawn, fx(g.px), fx(g.py),
                       g_line_clear(g.px, g.py, g.enemies[k].x, g.enemies[k].y));
    if (god)
        CHECK(g.wave >= 5 && g.kills >= 30, "god-mode autopilot gets through waves (wave %d)", g.wave);
    else {
        g.over_timer = 80;
        snprintf(name, sizeof name, "%s_end", tag);
        shot(&g, name);
    }
}

static void test_screens(void)
{
    static game_t g;
    g_input_t idle = { 0, 0, 0, 0, 0 }, fire = { 0, 0, 127, -60, 0 };
    int i;

    memset(&g, 0, sizeof g);
    game_reset(&g);
    shot(&g, "01_start");
    for (i = 0; i < 70; i++)
        game_tick(&g, &idle);
    shot(&g, "02_wave1_banner");
    for (i = 0; i < 500; i++)
        game_tick(&g, &fire);
    shot(&g, "03_combat");
    g.hp = 0; g.state = GS_OVER; g.over_timer = 80;
    shot(&g, "04_game_over");
    {
        g_input_t f = { 0, 0, 0, 0, BTN_FIRE };

        g.prev_buttons = 0;
        game_tick(&g, &f);
        CHECK(g.state == GS_PLAY && g.hp == P_MAX_HP, "fire restarts after game over");
    }
}

static void fuzz(void)
{
    static game_t g;
    unsigned s = 5;
    long tick;

    memset(&g, 0, sizeof g);
    game_reset(&g);
    for (tick = 0; tick < 200000; tick++) {
        g_input_t in;

        s = s * 1103515245u + 12345u;
        in.mx = (int8_t)((int)((s >> 8) % 255) - 127);
        in.my = (int8_t)((int)((s >> 12) % 255) - 127);
        in.ax = (int8_t)((int)((s >> 16) % 255) - 127);
        in.ay = (int8_t)((int)((s >> 20) % 255) - 127);
        in.buttons = (uint8_t)((s >> 28) & 7);
        game_tick(&g, &in);
        if ((tick % 29) == 0) {
            check_invariants(&g, tick);
            draw(&g);
        }
        if (failures > 20)
            break;
    }
    printf("fuzz: 200000 random ticks\n");
}

int main(int argc, char **argv)
{
    outdir = argc > 1 ? argv[1] : ".";
    render_init();
    printf("--- level ---\n");           test_level();
    printf("--- input ---\n");           test_input();
    printf("--- directions ---\n");      test_directions();
    printf("--- screenshots ---\n");     test_screens();
    printf("--- autopilot, god mode ---\n");
    words_max = words_sum = frames = 0;
    play(1, "god", 240);
    printf("  GPU words per frame: max %ld, mean %ld\n", words_max, frames ? words_sum / frames : 0);
    printf("--- autopilot, real ---\n");  play(0, "real", 600);
    printf("--- fuzz ---\n");            fuzz();
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
