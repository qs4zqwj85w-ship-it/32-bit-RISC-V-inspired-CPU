/* ===========================================================================
 *  input.h -- turn the bytes from the PC into game input and game time
 * ---------------------------------------------------------------------------
 *  Two kinds of sender share the USB serial link:
 *
 *  1. tools/pad_bridge.py (game controller), about 60 packets a second:
 *
 *         0xFF  seq  fwd  strafe  turn  buttons
 *
 *     fwd/strafe/turn are 0..254 with 127 = centre (the game sees value-127),
 *     buttons is BTN_* from game.h, and seq is the bridge's clock in 1/60 s
 *     ticks, counting 0..254 and wrapping.  0xFF never appears inside a
 *     packet, so a lost byte only costs that one packet: the parser resyncs
 *     at the next 0xFF.
 *
 *     The packets carry the controller's STATE (how far each stick is
 *     pushed), not "one step" key presses, so nothing piles up when a frame
 *     is slow, and seq says how much time really passed, so the game runs at
 *     real speed whatever the frame rate.
 *
 *  2. A plain serial terminal (keyboard), for when no controller is used:
 *     w/s walk, a/d turn, q/e strafe, space fire, r restart.  Each key holds
 *     its action for a short time, so the terminal's key repeat gives
 *     continuous movement.  Without the bridge's clock the game assumes
 *     IN_FALLBACK_TICKS ticks per frame.
 * ==========================================================================*/
#ifndef INPUT_H
#define INPUT_H

#include <stdint.h>
#include "game.h"

#define IN_MAX_TICKS        8     /* a very slow frame advances at most this */
#define IN_FALLBACK_TICKS   3     /* ticks per frame without the bridge      */
#define IN_BRIDGE_TIMEOUT  30     /* frames without a packet: bridge is gone */
#define IN_KEY_HOLD        10     /* ticks a key press keeps acting          */

typedef struct {
    /* packet parser */
    uint8_t  pkt[5];
    uint8_t  pos;              /* bytes of the current packet seen, 0 = idle */
    uint8_t  have_seq;
    uint8_t  last_seq;
    uint16_t pending_ticks;    /* time reported by packets since last frame  */
    uint16_t frames_quiet;     /* frames since the last packet               */

    g_input_t pad;             /* latest controller state                    */

    /* keyboard: value and remaining ticks per axis */
    int8_t   kb_fwd, kb_strafe, kb_turn;
    uint8_t  kb_fwd_t, kb_strafe_t, kb_turn_t, kb_fire_t, kb_start_t;
} in_state_t;

void in_init(in_state_t *s);
void in_byte(in_state_t *s, uint8_t b);      /* feed every received byte    */
int  in_frame_ticks(in_state_t *s);          /* once per frame: ticks to run */
void in_tick(in_state_t *s, g_input_t *out); /* once per tick: input to use  */

#endif /* INPUT_H */
