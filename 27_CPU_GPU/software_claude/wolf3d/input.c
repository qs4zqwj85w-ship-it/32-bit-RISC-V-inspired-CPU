/* ===========================================================================
 *  input.c -- see input.h
 * ==========================================================================*/
#include "input.h"

void in_init(in_state_t *s)
{
    uint8_t *p = (uint8_t *)s;
    uint32_t i;

    for (i = 0; i < sizeof *s; i++)
        p[i] = 0;
    s->frames_quiet = IN_BRIDGE_TIMEOUT;      /* no bridge until a packet */
}

static int8_t axis(uint8_t v)
{
    int r = (int)v - 127;

    return (int8_t)(r < -127 ? -127 : r > 127 ? 127 : r);
}

static void key(in_state_t *s, uint8_t b)
{
    switch (b) {
    case 'w': case 'W': s->kb_fwd = 127;     s->kb_fwd_t = IN_KEY_HOLD;    break;
    case 's': case 'S': s->kb_fwd = -127;    s->kb_fwd_t = IN_KEY_HOLD;    break;
    case 'e': case 'E': s->kb_strafe = 127;  s->kb_strafe_t = IN_KEY_HOLD; break;
    case 'q': case 'Q': s->kb_strafe = -127; s->kb_strafe_t = IN_KEY_HOLD; break;
    case 'd': case 'D': s->kb_turn = 90;     s->kb_turn_t = IN_KEY_HOLD;   break;
    case 'a': case 'A': s->kb_turn = -90;    s->kb_turn_t = IN_KEY_HOLD;   break;
    case ' ': case 'f': case 'F': s->kb_fire_t = 4;                        break;
    case 'r': case 'R': s->kb_start_t = 4;                                 break;
    default: break;
    }
}

void in_byte(in_state_t *s, uint8_t b)
{
    if (b == 0xFFu) {                         /* start of a packet, always */
        s->pos = 1;
        return;
    }
    if (s->pos == 0) {                        /* not in a packet: a key */
        key(s, b);
        return;
    }

    s->pkt[s->pos - 1] = b;
    if (++s->pos <= 5)
        return;
    s->pos = 0;

    /* complete packet: seq fwd strafe turn buttons */
    {
        uint8_t seq = s->pkt[0];

        if (seq < 255u && s->have_seq) {
            int d = (int)seq - (int)s->last_seq;

            if (d < 0)
                d += 255;
            if (d > 60)                       /* bridge restarted / long gap */
                d = 1;
            s->pending_ticks = (uint16_t)(s->pending_ticks + d);
            if (s->pending_ticks > 600)
                s->pending_ticks = 600;
        }
        s->last_seq = seq;
        s->have_seq = 1;
    }
    s->pad.fwd     = axis(s->pkt[1]);
    s->pad.strafe  = axis(s->pkt[2]);
    s->pad.turn    = axis(s->pkt[3]);
    s->pad.buttons = (uint8_t)(s->pkt[4] & (BTN_FIRE | BTN_RUN | BTN_START));
    s->frames_quiet = 0;
}

int in_frame_ticks(in_state_t *s)
{
    int n;

    if (s->frames_quiet >= IN_BRIDGE_TIMEOUT) {
        /* no controller bridge: forget its last state, assume a frame rate */
        s->pad.fwd = s->pad.strafe = s->pad.turn = 0;
        s->pad.buttons = 0;
        s->have_seq = 0;
        s->pending_ticks = 0;
        return IN_FALLBACK_TICKS;
    }
    s->frames_quiet++;

    n = s->pending_ticks;
    s->pending_ticks = 0;
    return n > IN_MAX_TICKS ? IN_MAX_TICKS : n;
}

static int8_t sat_add(int8_t a, int8_t b)
{
    int r = (int)a + (int)b;

    return (int8_t)(r < -127 ? -127 : r > 127 ? 127 : r);
}

void in_tick(in_state_t *s, g_input_t *out)
{
    *out = s->pad;

    if (s->kb_fwd_t)    { out->fwd    = sat_add(out->fwd, s->kb_fwd);       s->kb_fwd_t--; }
    if (s->kb_strafe_t) { out->strafe = sat_add(out->strafe, s->kb_strafe); s->kb_strafe_t--; }
    if (s->kb_turn_t)   { out->turn   = sat_add(out->turn, s->kb_turn);     s->kb_turn_t--; }
    if (s->kb_fire_t)   { out->buttons |= BTN_FIRE;  s->kb_fire_t--; }
    if (s->kb_start_t)  { out->buttons |= BTN_START; s->kb_start_t--; }
}
