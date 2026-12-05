/* ===========================================================================
 *  input.h -- bytes from the PC -> twin-stick input and game time
 * ---------------------------------------------------------------------------
 *  1. tools/pad_bridge.py --twin (game controller), about 60 packets/s:
 *
 *         0xFF  seq  mx  my  ax  ay  buttons
 *
 *     mx/my = left stick, ax/ay = right stick, in screen directions (y down),
 *     0..254 with 127 = centre.  buttons = BTN_* (game.h).  seq = the bridge's
 *     clock in 1/60 s ticks, 0..254 wrapping: the game runs exactly as many
 *     ticks as really passed.  0xFF never occurs inside a packet (resync).
 *
 *  2. A serial terminal: w/a/s/d move, i/j/k/l aim and fire, space fire,
 *     e dash, r restart.  Keys hold for a short time so key repeat gives
 *     continuous input; the game then assumes IN_FALLBACK_TICKS per frame.
 * ==========================================================================*/
#ifndef INPUT_H
#define INPUT_H

#include <stdint.h>
#include "game.h"

#define IN_MAX_TICKS        8
#define IN_FALLBACK_TICKS   3
#define IN_BRIDGE_TIMEOUT  30
#define IN_KEY_HOLD        10

typedef struct {
    uint8_t  pkt[6];
    uint8_t  pos;
    uint8_t  have_seq, last_seq;
    uint16_t pending_ticks;
    uint16_t frames_quiet;
    g_input_t pad;

    int8_t   kb_mx, kb_my, kb_ax, kb_ay;
    uint8_t  kb_move_t, kb_aim_t, kb_fire_t, kb_dash_t, kb_start_t;
} in_state_t;

void in_init(in_state_t *s);
void in_byte(in_state_t *s, uint8_t b);
int  in_frame_ticks(in_state_t *s);
void in_tick(in_state_t *s, g_input_t *out);

#endif /* INPUT_H */
