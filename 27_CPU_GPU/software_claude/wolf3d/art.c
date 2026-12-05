/* ===========================================================================
 *  art.c -- original wall textures (generated) and sprites (hand-drawn),
 *  converted at start-up into the vertical runs described in art.h.
 * ==========================================================================*/
#include "art.h"
#include "draw.h"

tex_col_t tex_cols[TEX_COUNT][TEX_SIZE];
uint16_t  tex_pal[TEX_COUNT][TEX_PAL];
uint16_t  tex_avg[TEX_COUNT];
uint8_t   tex_sig[TEX_COUNT][TEX_SIZE];
sprite_t  sprites[SPR_COUNT];
uint16_t  spr_pal[SC_COUNT];

/* ==========================================================================
 *  Wall textures
 * --------------------------------------------------------------------------
 *  Each is a pattern plus a 6-colour palette:
 *    [0] mortar / groove / panel border   [1..3] three surface shades
 *    [4] highlight (block top edge, rivet) [5] accent (moss)
 *  Patterns keep the number of colour changes per column small (<= ~12), so
 *  a wall column costs only that many GPU rectangles.
 * ========================================================================*/
enum { T_BLOCKS, T_PLANKS, T_PANELS };

typedef struct {
    uint8_t style, rows, bw, mortar, moss, bevel;
    uint8_t rgb[TEX_PAL][3];
} tex_def_t;

static const tex_def_t tex_def[TEX_COUNT] = {
    [1] = { T_BLOCKS, 4, 32, 2, 0, 1,      /* grey stone blocks */
            { { 64, 64, 70 }, { 150, 150, 156 }, { 136, 136, 142 }, { 122, 122, 128 },
              { 178, 178, 184 }, { 0, 0, 0 } } },
    [2] = { T_BLOCKS, 6, 16, 1, 0, 0,      /* red brick */
            { { 140, 130, 120 }, { 168, 64, 48 }, { 150, 54, 42 }, { 182, 78, 58 },
              { 196, 96, 72 }, { 0, 0, 0 } } },
    [3] = { T_BLOCKS, 4, 32, 2, 1, 1,      /* mossy stone */
            { { 58, 66, 58 }, { 112, 128, 112 }, { 100, 116, 100 }, { 124, 140, 120 },
              { 142, 160, 138 }, { 64, 120, 50 } } },
    [4] = { T_BLOCKS, 3, 32, 2, 0, 1,      /* sandstone */
            { { 120, 100, 70 }, { 206, 180, 124 }, { 192, 166, 112 }, { 214, 190, 136 },
              { 230, 208, 158 }, { 0, 0, 0 } } },
    [5] = { T_PANELS, 2, 32, 2, 0, 0,      /* blue steel panels */
            { { 32, 46, 84 }, { 70, 100, 168 }, { 62, 90, 152 }, { 78, 110, 180 },
              { 176, 196, 226 }, { 0, 0, 0 } } },
    [6] = { T_PLANKS, 0, 8, 1, 0, 0,       /* wooden planks */
            { { 66, 42, 22 }, { 134, 88, 46 }, { 120, 78, 40 }, { 146, 98, 54 },
              { 160, 110, 62 }, { 0, 0, 0 } } },
    [7] = { T_BLOCKS, 6, 16, 1, 0, 0,      /* dark brick */
            { { 60, 50, 48 }, { 122, 38, 36 }, { 108, 32, 30 }, { 134, 46, 42 },
              { 150, 60, 56 }, { 0, 0, 0 } } },
    [8] = { T_BLOCKS, 4, 16, 1, 0, 0,      /* glazed yellow tiles */
            { { 110, 100, 40 }, { 204, 190, 82 }, { 190, 176, 72 }, { 214, 202, 96 },
              { 236, 224, 130 }, { 0, 0, 0 } } },
};

static uint32_t hash32(uint32_t x)
{
    x ^= x >> 16; x *= 0x7FEB352Du;
    x ^= x >> 15; x *= 0x846CA68Bu;
    x ^= x >> 16;
    return x;
}

static int texel(int t, int x, int y)
{
    const tex_def_t *d = &tex_def[t];

    if (d->style == T_PLANKS) {
        int plank = x / d->bw, xx = x % d->bw;

        if (xx < d->mortar || y < 2 || y >= 62)
            return 0;
        return 1 + (int)(hash32((uint32_t)(plank * 13 + t)) % 3u);
    } else {
        int band = y * d->rows / TEX_SIZE;
        int y0   = band * TEX_SIZE / d->rows;
        int y1   = (band + 1) * TEX_SIZE / d->rows;
        int yy   = y - y0;
        int off  = (d->style == T_BLOCKS && (band & 1)) ? d->bw / 2 : 0;
        int xs   = (x + off) % TEX_SIZE;
        int xx   = xs % d->bw;

        if (yy < d->mortar || xx < d->mortar)
            return 0;
        if (d->style == T_PANELS) {
            int ry = (yy == d->mortar + 3) || (yy == y1 - y0 - 4);
            int rx = (xx == d->mortar + 3) || (xx == d->bw - 4);

            if (rx && ry)
                return 4;                               /* rivet */
            return 1 + ((band + xs / d->bw) & 1);
        }
        if (d->moss && band == d->rows - 1 &&
            yy > (y1 - y0) - 3 - (int)(hash32((uint32_t)(x * 3 + t)) % 7u))
            return 5;                                   /* moss along the floor */
        if (d->bevel && yy == d->mortar)
            return 4;                                   /* lit top edge */
        return 1 + (int)(hash32((uint32_t)(band * 16 + xs / d->bw + t * 131)) % 3u);
    }
}

static int same_tex_col(const tex_col_t *a, const tex_col_t *b)
{
    int k;

    if (a->n != b->n)
        return 0;
    for (k = 0; k < a->n; k++)
        if (a->start[k] != b->start[k] || a->color[k] != b->color[k])
            return 0;
    return 1;
}

static void build_textures(void)
{
    int t, x, y, k;

    for (t = 1; t < TEX_COUNT; t++) {
        uint32_t sum[3] = { 0, 0, 0 };

        for (k = 0; k < TEX_PAL; k++)
            tex_pal[t][k] = RGB(tex_def[t].rgb[k][0], tex_def[t].rgb[k][1],
                                tex_def[t].rgb[k][2]);
        for (x = 0; x < TEX_SIZE; x++) {
            tex_col_t *c = &tex_cols[t][x];
            int prev = -1;

            c->n = 0;
            for (y = 0; y < TEX_SIZE; y++) {
                int v = texel(t, x, y);

                for (k = 0; k < 3; k++)
                    sum[k] += tex_def[t].rgb[v][k];
                if (v == prev)
                    continue;
                prev = v;
                if (c->n == TEX_RUNS)
                    continue;          /* too many changes: last run absorbs the rest */
                c->start[c->n] = (uint8_t)y;
                c->color[c->n] = (uint8_t)v;
                c->n++;
            }
        }
        tex_avg[t] = RGB(sum[0] >> 12, sum[1] >> 12, sum[2] >> 12);   /* / 4096 texels */
        for (x = 0; x < TEX_SIZE; x++) {
            int s;

            for (s = 0; s < x; s++)
                if (same_tex_col(&tex_cols[t][s], &tex_cols[t][x]))
                    break;
            tex_sig[t][x] = (uint8_t)s;
        }
    }
}

/* ==========================================================================
 *  Sprites: character grids.  '.' is transparent; other letters are colours
 *  (see sc_of).  Every row of a sprite must be exactly its width.
 * ========================================================================*/
static int sc_of(char c)
{
    switch (c) {
    case 'K': return SC_BLACK;      case 'H': return SC_HELMET;
    case 'h': return SC_HELMET_HI;  case 'S': return SC_SKIN;
    case 's': return SC_SKIN_SH;    case 'E': return SC_EYE;
    case 'M': return SC_MOUTH;      case 'U': return SC_UNIFORM;
    case 'u': return SC_UNIFORM_SH; case 'B': return SC_BELT;
    case 'b': return SC_BUCKLE;     case 'P': return SC_PANTS;
    case 'p': return SC_PANTS_SH;   case 'G': return SC_GUN;
    case 'g': return SC_GUN_MID;    case 'l': return SC_GUN_HI;
    case 'Y': return SC_FLASH;      case 'W': return SC_FLASH_HOT;
    case 'R': return SC_BLOOD;      case 'r': return SC_BLOOD_DK;
    case 'A': return SC_BOX;        case 'a': return SC_BOX_SH;
    case 'X': return SC_KIT;        case 'w': return SC_KIT_SH;
    case 'C': return SC_CROSS;
    default:  return -1;            /* '.' and anything unknown: transparent */
    }
}

/* Guard, standing, facing the player.  24 x 32, feet on row 30. */
static const char *const guard_rows[32] = {
    "........................",
    "........................",
    "........hhhhhhh.........",
    ".......hHHHHHHHh........",
    "......hHHHHHHHHHh.......",
    "......KKKKKKKKKKK.......",
    ".......SSSSSSSSS........",
    ".......SEESSSEES........",
    ".......SSSSsSSSS........",
    ".......SSSMMMSSS........",
    "........sSSSSSs.........",
    ".........uSSSu..........",
    "......uUUUUUUUUUu.......",
    ".....uUUUUUUUUUUUu......",
    "....UUUUuUUUUUuUUUU.....",
    "....UUUUuUUbUUuUUUU.....",
    "....UUU.uUUUUUu.UUU.....",
    "....UUU.uUUUUUu.UUU.....",
    "....SSs.BBBbBBB.sSS.....",
    "....SSs.uUUUUUu.sSS.....",
    "........PPPPPPP.........",
    "........PPPpPPP.........",
    "........PPP.PPP.........",
    "........PPP.PPP.........",
    "........PPP.PPP.........",
    "........PPp.pPP.........",
    "........PPp.pPP.........",
    "........PPp.pPP.........",
    "........PPp.pPP.........",
    "........KKK.KKK.........",
    ".......KKKK.KKKK........",
    "........................",
};

/* Walking: legs apart (replaces rows 20..30 of the standing guard). */
static const char *const stride_rows[11] = {
    "........PPPPPPP.........",
    ".......PPPPpPPPP........",
    ".......PPP...PPP........",
    "......PPP.....PPP.......",
    "......PPp.....pPP.......",
    ".....PPp.......pPP......",
    ".....PPp.......pPP......",
    ".....PPp.......pPP......",
    ".....PPp.......pPP......",
    "....KKKK.......KKKK.....",
    "....KKKK.......KKKK.....",
};

/* Gun raised at the player (drawn over the guard, rows 15..17). */
static const char *const aim_rows[3] = {
    ".......SSGGGGGSS........",
    ".........GgggG..........",
    "..........GlG...........",
};

/* Muzzle flash (drawn over the aiming guard, rows 12..18). */
static const char *const flash_rows[7] = {
    "...........Y............",
    ".........Y.Y.Y..........",
    "..........YWY...........",
    "........YYWWWYY.........",
    "..........YWY...........",
    ".........Y.Y.Y..........",
    "...........Y............",
};

/* Fallen guard (rows 25..30). */
static const char *const corpse_rows[6] = {
    "......hHHh..............",
    ".....hHSSSKuUUUUUPPPPKK.",
    "....RhSSESKUUUbUUPPPPKKr",
    "...rRRSSSsKuUUUUUPpPPKKr",
    "..rrRRRRRRRRRRRRRRRRRrr.",
    "....rrrrrrrrrrrrrrrr....",
};

/* First-aid kit (rows 22..29). */
static const char *const kit_rows[8] = {
    "......XXXXXXXXXXXX......",
    "......XXXXXCCXXXXX......",
    "......XXXXXCCXXXXX......",
    "......XXXCCCCCCXXX......",
    "......XXXCCCCCCXXX......",
    "......XXXXXCCXXXXX......",
    "......XXXXXCCXXXXX......",
    "......wwwwwwwwwwww......",
};

/* Box of ammunition (rows 23..29). */
static const char *const ammo_rows[7] = {
    ".........b.b.b..........",
    ".........b.b.b..........",
    "......AAAAAAAAAAAA......",
    "......AaaaaaaaaaaA......",
    "......AAAAAAAAAAAA......",
    "......AAAAAAAAAAAA......",
    "......aaaaaaaaaaaa......",
};

/* The player's gun, seen from behind.  32 x 32 (rows 28..31 repeat row 27). */
static const char *const gun_rows[28] = {
    "..............ll................",
    "..............gl................",
    ".............GglG...............",
    ".............GglG...............",
    ".............GglG...............",
    ".............GglG...............",
    ".............GglG...............",
    "............GGglGG..............",
    "...........GGGglGGG.............",
    "..........GGGGglGGGG............",
    "..........GgggglggggG...........",
    "..........GGGGGGGGGGG...........",
    ".........SSGGGGGGGGGSS..........",
    "........SSSSGGGGGGGSSSS.........",
    ".......SSSSSSGGGGGSSSSSS........",
    "......sSSSSSSGGGGGSSSSSSs.......",
    "......sSSSSSsGGGGGsSSSSSs.......",
    ".....UsSSSSSsGGGGGsSSSSSsU......",
    ".....UUsSSSsGGGGGGGsSSSsUU......",
    "....UUUUsssGGGGGGGGGsssUUUU.....",
    "....UUUUU..GGGGGGGGG..UUUUU.....",
    "...UUUUUU..GGGGGGGGG..UUUUUU....",
    "...UUUUUU...GGGGGGG...UUUUUU....",
    "..UUUUUUU...GGGGGGG...UUUUUUU...",
    "..UUUUUUU....GGGGG....UUUUUUU...",
    ".UUUUUUUU....GGGGG....UUUUUUUU..",
    ".UUUUUUUU.............UUUUUUUU..",
    "UUUUUUUUU.............UUUUUUUUU.",
};

static char canvas[SPR_ROWS][SPR_MAX_W];
static int  art_errors;

static int slen(const char *s)
{
    int n = 0;

    while (s[n])
        n++;
    return n;
}

static void canvas_clear(void)
{
    int x, y;

    for (y = 0; y < SPR_ROWS; y++)
        for (x = 0; x < SPR_MAX_W; x++)
            canvas[y][x] = '.';
}

/* Draw `n` rows starting at canvas row `first`; '.' leaves what is there. */
static void canvas_put(int first, const char *const *rows, int n, int w)
{
    int r, x;

    for (r = 0; r < n; r++) {
        if (slen(rows[r]) != w)
            art_errors++;
        for (x = 0; x < w && rows[r][x]; x++)
            if (rows[r][x] != '.')
                canvas[first + r][x] = rows[r][x];
    }
}

static void canvas_to_sprite(sprite_t *s, int w)
{
    int x, y;

    s->w = (uint8_t)w;
    for (x = 0; x < w; x++) {
        spr_col_t *c = &s->cols[x];
        int prev = -1;

        c->n = 0;
        for (y = 0; y < SPR_ROWS; y++) {
            int v = sc_of(canvas[y][x]);

            if (v == prev && v >= 0) {
                c->y1[c->n - 1] = (uint8_t)(y + 1);
                continue;
            }
            prev = v;
            if (v < 0)
                continue;
            if (c->n == SPR_RUNS) {
                art_errors++;                   /* column too detailed */
                prev = -1;
                continue;
            }
            c->y0[c->n] = (uint8_t)y;
            c->y1[c->n] = (uint8_t)(y + 1);
            c->color[c->n] = (uint8_t)v;
            c->n++;
        }
    }
}

static const uint8_t spr_rgb[SC_COUNT][3] = {
    [SC_BLACK]      = {  22,  22,  26 }, [SC_HELMET]     = {  72,  82,  70 },
    [SC_HELMET_HI]  = { 104, 116, 100 }, [SC_SKIN]       = { 228, 178, 138 },
    [SC_SKIN_SH]    = { 190, 140, 105 }, [SC_EYE]        = {  30,  20,  20 },
    [SC_MOUTH]      = { 122,  44,  40 }, [SC_UNIFORM]    = { 122, 120,  98 },
    [SC_UNIFORM_SH] = {  94,  92,  74 }, [SC_BELT]       = {  62,  46,  28 },
    [SC_BUCKLE]     = { 222, 192,  84 }, [SC_PANTS]      = {  90,  92,  80 },
    [SC_PANTS_SH]   = {  68,  70,  60 }, [SC_GUN]        = {  42,  42,  46 },
    [SC_GUN_MID]    = {  92,  92,  98 }, [SC_GUN_HI]     = { 152, 152, 162 },
    [SC_FLASH]      = { 255, 220,  70 }, [SC_FLASH_HOT]  = { 255, 255, 230 },
    [SC_BLOOD]      = { 150,  16,  16 }, [SC_BLOOD_DK]   = { 100,  10,  10 },
    [SC_BOX]        = { 150, 120,  46 }, [SC_BOX_SH]     = { 100,  80,  30 },
    [SC_KIT]        = { 236, 236, 236 }, [SC_KIT_SH]     = { 170, 170, 170 },
    [SC_CROSS]      = { 212,  24,  24 }, [SC_HIT]        = { 255, 150, 140 },
};

static void build_sprites(void)
{
    int k;

    for (k = 0; k < SC_COUNT; k++)
        spr_pal[k] = RGB(spr_rgb[k][0], spr_rgb[k][1], spr_rgb[k][2]);

    canvas_clear(); canvas_put(0, guard_rows, 32, 24);
    canvas_to_sprite(&sprites[SPR_GUARD], 24);

    canvas_clear(); canvas_put(0, guard_rows, 20, 24); canvas_put(20, stride_rows, 11, 24);
    canvas_to_sprite(&sprites[SPR_GUARD_STRIDE], 24);

    canvas_clear(); canvas_put(15, aim_rows, 3, 24);
    canvas_to_sprite(&sprites[SPR_AIM], 24);

    canvas_clear(); canvas_put(12, flash_rows, 7, 24);
    canvas_to_sprite(&sprites[SPR_FLASH], 24);

    canvas_clear(); canvas_put(25, corpse_rows, 6, 24);
    canvas_to_sprite(&sprites[SPR_CORPSE], 24);

    canvas_clear(); canvas_put(22, kit_rows, 8, 24);
    canvas_to_sprite(&sprites[SPR_KIT], 24);

    canvas_clear(); canvas_put(23, ammo_rows, 7, 24);
    canvas_to_sprite(&sprites[SPR_AMMO], 24);

    canvas_clear(); canvas_put(0, gun_rows, 28, 32);
    for (k = 28; k < 32; k++)
        canvas_put(k, &gun_rows[27], 1, 32);
    canvas_to_sprite(&sprites[SPR_GUN], 32);
}

int art_init(void)
{
    art_errors = 0;
    build_textures();
    build_sprites();
    return art_errors;
}
