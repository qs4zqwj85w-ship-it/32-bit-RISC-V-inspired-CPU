/* ===========================================================================
 *  render.h -- draw one frame of the game through draw.h
 * ---------------------------------------------------------------------------
 *  Order (painter's algorithm, back to front):
 *    floor (CLEAR), ceiling + wall per ray column      raycast.c
 *    guards and pickups, far to near, each clipped per column against the
 *    wall distance so walls hide them correctly
 *    first-person gun, crosshair, status bar, messages
 * ==========================================================================*/
#ifndef RENDER_H
#define RENDER_H

#include "game.h"

void render_init(void);
void render_frame(const game_t *g);

#endif /* RENDER_H */
