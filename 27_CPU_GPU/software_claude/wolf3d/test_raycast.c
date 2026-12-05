/* ===========================================================================
 *  test_raycast.c -- host test for raycast.c (no FPGA, no GPU, no MMIO)
 * ---------------------------------------------------------------------------
 *  The reference here is deliberately NOT the same code path as the thing it
 *  checks: it marches along each ray in double precision at a fixed 1/1500
 *  cell step and stops at the first solid cell.  raycast.c uses integer DDA.
 *  Agreement therefore means the fixed-point DDA landed on the same cell at
 *  the same distance, not that two copies of one formula agree.
 *
 *  Checked per column, over several cameras:
 *    - the wall tile the ray hits,
 *    - the perpendicular distance (within 1% + 0.02 cells; the fixed-point
 *      reciprocal uses interpolated table samples),
 *    - the projected top/bottom scanlines against RC_HORIZON/RC_WALL_SCALE
 *      (within 2 pixels).
 *  Plus map bounds and the collision mover.
 *
 *  A ray that passes exactly through a map corner is genuinely ambiguous (two
 *  cells are equally valid answers), so each column is compared at three very
 *  slightly different ray angles and skipped if they disagree.
 *
 *  Build and run: ./test.sh
 * ==========================================================================*/
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include "raycast.h"

#define TAU 6.283185307179586476925286766559

static int failures;
static int checks;

/* --------------------------------------------------------------------------
 *  Independent reference: brute-force ray march in double precision.
 *  `dangle` (radians) perturbs only the direction, never the projection.
 * ------------------------------------------------------------------------*/
static void ref_march(const rc_camera_t *cam, int ai, int off, double dangle,
                      uint8_t *tile, double *perp)
{
    const double a  = TAU * (double)ai / (double)RC_ANGLE_UNITS + dangle;
    const double dx = cos(a);
    const double dy = sin(a);
    double       t;

    *tile = 0;
    for (t = 0.0; t < 64.0; t += 1.0 / 1500.0) {
        double px = (double)cam->x / (double)RC_ONE + t * dx;
        double py = (double)cam->y / (double)RC_ONE + t * dy;
        int    id = rc_cell_at(&rc_wolf_world, (int)floor(px), (int)floor(py));

        if (id) {
            *tile = (uint8_t)id;
            *perp = t * cos(TAU * (double)off / (double)RC_ANGLE_UNITS);
            return;
        }
    }
    *perp = 64.0;
}

/* Projection, recomputed from the reference distance. */
static void ref_span(double perp, int *top, int *bot)
{
    double h = (double)RC_WALL_SCALE / perp;
    double t = (double)RC_HORIZON - h * 0.5;
    double b = t + h - 1.0;

    if (h < 1.0) {
        t = (double)RC_HORIZON;
        b = t;
    }
    if (t < 0.0) t = 0.0;
    if (t > RC_SCREEN_H - 1) t = RC_SCREEN_H - 1;
    if (b < 0.0) b = 0.0;
    if (b > RC_SCREEN_H - 1) b = RC_SCREEN_H - 1;
    *top = (int)t;
    *bot = (int)b;
}

static void check_camera(const char *name, int32_t x, int32_t y, uint16_t angle)
{
    rc_camera_t cam;
    rc_col_t    cols[RC_COLS];
    int         i, skipped = 0, misses = 0;
    int         bad_tile = 0, bad_dist = 0, bad_span = 0;

    cam.x     = x;
    cam.y     = y;
    cam.angle = angle;

    if (rc_cell_at(&rc_wolf_world, x >> 16, y >> 16) != 0) {
        printf("  %-22s FAIL: camera starts inside a solid cell\n", name);
        failures++;
        return;
    }

    rc_cast(&rc_wolf_world, &cam, cols, RC_COLS);

    for (i = 0; i < RC_COLS; i++) {
        int     off = i - RC_COLS / 2;
        int     ai  = ((int)cam.angle + off) % RC_ANGLE_UNITS;
        uint8_t t0, tm, tp;
        double  p0, pm, pp;
        int     rtop, rbot;
        double  tol;

        if (ai < 0)
            ai += RC_ANGLE_UNITS;

        /* The demo map is sealed, so every one of the 320 pixels must be
         * looking at a wall or at ceiling/floor between two walls. */
        if (cols[i].tile == 0)
            misses++;

        ref_march(&cam, ai, off, 0.0,     &t0, &p0);
        ref_march(&cam, ai, off, -1.0e-4, &tm, &pm);
        ref_march(&cam, ai, off, 1.0e-4,  &tp, &pp);

        /* The march is quantised, so compare masks exactly but distances with a
         * tolerance: a real corner graze moves the hit by much more than that. */
        if (t0 != tm || t0 != tp ||
            fabs(p0 - pm) > 0.01 || fabs(p0 - pp) > 0.01) {
            skipped++;          /* corner graze: both answers are valid */
            continue;
        }
        checks++;

        ref_span(p0, &rtop, &rbot);

        if (cols[i].tile != t0) {
            if (bad_tile < 4)
                printf("  %-22s col %3d: tile %u, reference says %u\n",
                       name, i, cols[i].tile, t0);
            bad_tile++;
        }

        tol = 0.02 + fabs(p0) * 0.01;
        if (fabs((double)cols[i].dist / (double)RC_ONE - p0) > tol) {
            if (bad_dist < 4)
                printf("  %-22s col %3d: dist %.3f, reference %.3f\n",
                       name, i, (double)cols[i].dist / (double)RC_ONE, p0);
            bad_dist++;
        }

        if (abs((int)cols[i].top - rtop) > 2 || abs((int)cols[i].bot - rbot) > 2) {
            if (bad_span < 4)
                printf("  %-22s col %3d: span %d..%d, reference %d..%d\n",
                       name, i, cols[i].top, cols[i].bot, rtop, rbot);
            bad_span++;
        }

        /* self-consistency, independent of the reference */
        if (cols[i].bot < cols[i].top ||
            cols[i].top < 0 || cols[i].bot > RC_SCREEN_H - 1 ||
            cols[i].dist <= 0 || cols[i].side > 1) {
            printf("  %-22s col %3d: bad column %d..%d dist %d side %u\n",
                   name, i, cols[i].top, cols[i].bot,
                   (int)cols[i].dist, cols[i].side);
            failures++;
        }
    }

    checks += 4;
    if (misses) {
        printf("  %-22s FAIL: %d columns hit nothing\n", name, misses);
        failures++;
    }
    if (bad_tile) { printf("  %-22s FAIL: %d wrong tiles\n", name, bad_tile); failures++; }
    if (bad_dist) { printf("  %-22s FAIL: %d wrong distances\n", name, bad_dist); failures++; }
    if (bad_span) { printf("  %-22s FAIL: %d wrong scanline spans\n", name, bad_span); failures++; }

    if (!bad_tile && !bad_dist && !bad_span && !misses)
        printf("  %-22s ok (%d/%d compared, no ray misses, "
               "%d corner-grazes skipped)\n",
               name, RC_COLS - skipped, RC_COLS, skipped);
}

/* --------------------------------------------------------------------------
 *  Map / collision tests
 * ------------------------------------------------------------------------*/
static void expect_cell(const char *what, int cx, int cy, int want_solid)
{
    int got = rc_cell_at(&rc_wolf_world, cx, cy);

    checks++;
    if ((got != 0) != (want_solid != 0)) {
        printf("  %-30s FAIL (cell %d,%d = %d)\n", what, cx, cy, got);
        failures++;
    }
}

static void test_map(void)
{
    expect_cell("outside left is wall",    -1, 5, 1);
    expect_cell("outside top is wall",      5, -1, 1);
    expect_cell("outside right is wall",    RC_MAP_W, 5, 1);
    expect_cell("outside bottom is wall",   5, RC_MAP_H, 1);
    expect_cell("border (0,0) is wall",     0, 0, 1);
    expect_cell("border (15,15) is wall",   RC_MAP_W - 1, RC_MAP_H - 1, 1);
    expect_cell("spawn cell (3,3) is empty", 3, 3, 0);
    printf("  map bounds / cells              ok\n");
}

static void test_open_edge(void)
{
    static const uint8_t empty_row[2] = { 0, 0 };
    static const uint8_t *const rows[2] = { empty_row, empty_row };
    static const rc_world_t world = { rows, 2, 2 };
    rc_camera_t cam = { RC_ONE + RC_ONE / 2,
                        RC_ONE + RC_ONE / 2, 0 };
    rc_col_t col;

    rc_cast(&world, &cam, &col, 1);
    checks++;
    if (col.tile != 1) {
        printf("  open-map edge is solid          FAIL (tile %u)\n", col.tile);
        failures++;
    } else {
        printf("  open-map edge is solid          ok\n");
    }
}

static void test_walk(void)
{
    rc_camera_t cam;
    int         i, inside = 0;
    int32_t     start;

    /* Open ground: one forward step moves roughly RC_STEP along +x. */
    cam.x = 4 * RC_ONE + RC_ONE / 2;
    cam.y = 3 * RC_ONE + RC_ONE / 2;
    cam.angle = 0;
    start = cam.x;
    rc_move(&rc_wolf_world, &cam, RC_STEP, 0);
    checks++;
    if (cam.x <= start || cam.x - start > RC_STEP + 256) {
        printf("  walk forward                    FAIL (dx %d)\n",
               (int)(cam.x - start));
        failures++;
    } else {
        printf("  walk forward                    ok (dx %d)\n",
               (int)(cam.x - start));
    }

    /* A large call must not jump across the solid tile at (2,3). */
    cam.x = 3 * RC_ONE + RC_ONE / 2;
    cam.y = 3 * RC_ONE + RC_ONE / 2;
    cam.angle = 0;
    rc_move(&rc_wolf_world, &cam, -2 * RC_ONE, 0);
    checks++;
    if (cam.x < 3 * RC_ONE + RC_PLAYER_RADIUS) {
        printf("  large move cannot tunnel       FAIL (x %.3f)\n",
               (double)cam.x / (double)RC_ONE);
        failures++;
    } else {
        printf("  large move cannot tunnel       ok (x %.3f)\n",
               (double)cam.x / (double)RC_ONE);
    }

    /* Wall ahead: walking west into the border must never enter cell 0. */
    cam.x = 3 * RC_ONE;
    cam.y = 10 * RC_ONE;
    cam.angle = 512;                                   /* west */
    for (i = 0; i < 400; i++)
        rc_move(&rc_wolf_world, &cam, RC_STEP, 0);
    checks++;
    if ((cam.x >> 16) < 1 ||
        rc_cell_at(&rc_wolf_world, cam.x >> 16, cam.y >> 16)) {
        printf("  walk into wall                  FAIL (x %.3f)\n",
               (double)cam.x / (double)RC_ONE);
        failures++;
    } else {
        printf("  walk into wall                  ok (stopped at x %.3f)\n",
               (double)cam.x / (double)RC_ONE);
    }

    /* Wander: every reachable position must stay out of solid cells. */
    cam.x = 4 * RC_ONE + RC_ONE / 2;
    cam.y = 3 * RC_ONE + RC_ONE / 2;
    cam.angle = 0;
    for (i = 0; i < 2000; i++) {
        int32_t fwd  = (i & 1) ? RC_STEP : -RC_STEP;
        int32_t side = (i % 3 == 0) ? RC_STEP : 0;

        cam.angle = (uint16_t)((cam.angle + 37) & 1023);
        rc_move(&rc_wolf_world, &cam, fwd, side);
        if (rc_cell_at(&rc_wolf_world, cam.x >> 16, cam.y >> 16))
            inside++;
    }
    checks++;
    if (inside) {
        printf("  wander 2000 steps               FAIL (%d inside walls)\n", inside);
        failures++;
    } else {
        printf("  wander 2000 steps               ok (never inside a wall)\n");
    }
}

int main(void)
{
    printf("raycast host test (%dx%d map, %d rays over %d angle units)\n",
           RC_MAP_W, RC_MAP_H, RC_COLS, RC_COLS);

    /* Spawn view, then awkward headings and off-centre positions so the DDA
     * is exercised on both axes and on non-axis-aligned rays. */
    check_camera("spawn (3.5,3.5) a=0",    3 * RC_ONE + RC_ONE / 2,
                                          3 * RC_ONE + RC_ONE / 2, 0);
    check_camera("open (4.37,10.61) 137", (int32_t)(4.37 * RC_ONE),
                                          (int32_t)(10.61 * RC_ONE), 137);
    check_camera("open (12.23,5.79) 733", (int32_t)(12.23 * RC_ONE),
                                          (int32_t)(5.79 * RC_ONE), 733);
    check_camera("open (8.50,12.50) 291", 8 * RC_ONE + RC_ONE / 2,
                                          12 * RC_ONE + RC_ONE / 2, 291);
    check_camera("open (1.50,10.50) 830", RC_ONE + RC_ONE / 2,
                                          10 * RC_ONE + RC_ONE / 2, 830);
    check_camera("corner (14.5,14.5) 0",   14 * RC_ONE + RC_ONE / 2,
                                          14 * RC_ONE + RC_ONE / 2, 0);

    {
        rc_camera_t cam;
        cam.x = 3 * RC_ONE + RC_ONE / 2;
        cam.y = 3 * RC_ONE + RC_ONE / 2;
        cam.angle = 0;
        rc_move(&rc_wolf_world, &cam, 0, RC_STEP);
        rc_move(&rc_wolf_world, &cam, 0, RC_STEP);
        check_camera("spawn + 2 e strafes", cam.x, cam.y, cam.angle);
    }

    test_open_edge();
    test_map();
    test_walk();

    printf("%d checks, %d failures\n", checks, failures);
    if (failures) {
        printf("FAIL\n");
        return 1;
    }
    printf("PASS\n");
    return 0;
}
