/* ===========================================================================
 *  art.h -- wall textures and pixel-art sprites, as vertical runs
 * ---------------------------------------------------------------------------
 *  The GPU fills rectangles; it cannot scale an image.  So every texture and
 *  sprite is stored as, per column, a short list of vertical runs of one
 *  colour ("rows 0..5 mortar, 6..21 stone, ...").  A wall column or sprite
 *  column is then drawn as one rectangle per run, stretched to its on-screen
 *  height: textured walls and scaled sprites with a few rectangles each.
 *
 *  All art is original: the wall textures are generated from a handful of
 *  parameters in art.c, and the sprites are hand-drawn character grids there.
 * ==========================================================================*/
#ifndef ART_H
#define ART_H

#include <stdint.h>

/* ---- wall textures: 64x64 texels, indexed by map tile id 1..8 ----------- */
#define TEX_SIZE    64
#define TEX_COUNT   9                 /* [0] unused */
#define TEX_RUNS    16                /* most runs kept per texture column */
#define TEX_PAL     6                 /* colours per texture */

typedef struct {
    uint8_t n;                        /* runs in this column */
    uint8_t start[TEX_RUNS];          /* first texel row; a run ends where the next starts (or 64) */
    uint8_t color[TEX_RUNS];          /* index into the texture's palette */
} tex_col_t;

extern tex_col_t tex_cols[TEX_COUNT][TEX_SIZE];
extern uint16_t  tex_pal[TEX_COUNT][TEX_PAL];   /* RGB565 */
extern uint16_t  tex_avg[TEX_COUNT];            /* for far-away walls */
/* tex_sig[t][x]: the first column of texture t whose runs are identical to
 * column x.  Equal signatures draw identical rectangles (render.c merges them). */
extern uint8_t   tex_sig[TEX_COUNT][TEX_SIZE];

/* ---- sprites: up to 32x32 texels, 32 texels = one cell tall ------------- */
#define SPR_MAX_W   32
#define SPR_ROWS    32
#define SPR_RUNS    16

enum {
    SPR_GUARD, SPR_GUARD_STRIDE, SPR_AIM, SPR_FLASH, SPR_CORPSE,
    SPR_KIT, SPR_AMMO, SPR_GUN, SPR_COUNT
};

/* sprite palette indices (art.c spr_rgb) */
enum {
    SC_BLACK, SC_HELMET, SC_HELMET_HI, SC_SKIN, SC_SKIN_SH, SC_EYE, SC_MOUTH,
    SC_UNIFORM, SC_UNIFORM_SH, SC_BELT, SC_BUCKLE, SC_PANTS, SC_PANTS_SH,
    SC_GUN, SC_GUN_MID, SC_GUN_HI, SC_FLASH, SC_FLASH_HOT, SC_BLOOD, SC_BLOOD_DK,
    SC_BOX, SC_BOX_SH, SC_KIT, SC_KIT_SH, SC_CROSS, SC_HIT, SC_COUNT
};

typedef struct {
    uint8_t n;
    uint8_t y0[SPR_RUNS], y1[SPR_RUNS];   /* rows y0 <= y < y1 */
    uint8_t color[SPR_RUNS];              /* SC_* */
} spr_col_t;

typedef struct {
    uint8_t   w;                          /* columns used */
    spr_col_t cols[SPR_MAX_W];
} sprite_t;

extern sprite_t sprites[SPR_COUNT];
extern uint16_t spr_pal[SC_COUNT];        /* RGB565 */

/* Build everything (once, at start).  Returns the number of malformed art
 * rows found (0 expected; the host test checks it). */
int art_init(void);

#endif /* ART_H */
