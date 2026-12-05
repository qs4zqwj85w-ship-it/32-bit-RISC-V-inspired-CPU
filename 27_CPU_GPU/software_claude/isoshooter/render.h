/* render.h -- draw one frame of ISO SIEGE through draw.h (see render.c) */
#ifndef RENDER_H
#define RENDER_H

#include "game.h"

void render_init(void);
void render_frame(const game_t *g);

#endif
