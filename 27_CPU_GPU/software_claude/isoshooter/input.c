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
    s->frames_quiet = IN_BRIDGE_TIMEOUT;
}

static int8_t axis(uint8_t v)
{
    int r = (int)v - 127;

    return (int8_t)(r < -127 ? -127 : r > 127 ? 127 : r);
}

static void key(in_state_t *s, uint8_t b)
{
    switch (b) {
    case 'w': case 'W': s->kb_mx = 0;    s->kb_my = -127; s->kb_move_t = IN_KEY_HOLD; break;
    case 's': case 'S': s->kb_mx = 0;    s->kb_my = 127;  s->kb_move_t = IN_KEY_HOLD; break;
    case 'a': case 'A': s->kb_mx = -127; s->kb_my = 0;    s->kb_move_t = IN_KEY_HOLD; break;
    case 'd': case 'D': s->kb_mx = 127;  s->kb_my = 0;    s->kb_move_t = IN_KEY_HOLD; break;
    case 'i': case 'I': s->kb_ax = 0;    s->kb_ay = -127; s->kb_aim_t = IN_KEY_HOLD; break;
    case 'k': case 'K': s->kb_ax = 0;    s->kb_ay = 127;  s->kb_aim_t = IN_KEY_HOLD; break;
    case 'j': case 'J': s->kb_ax = -127; s->kb_ay = 0;    s->kb_aim_t = IN_KEY_HOLD; break;
    case 'l': case 'L': s->kb_ax = 127;  s->kb_ay = 0;    s->kb_aim_t = IN_KEY_HOLD; break;
    case ' ': s->kb_fire_t = 4; break;
    case 'e': case 'E': s->kb_dash_t = 3; break;
    case 'r': case 'R': s->kb_start_t = 4; break;
    default: break;
    }
}

void in_byte(in_state_t *s, uint8_t b)
{
    if (b == 0xFFu) {
        s->pos = 1;
        return;
    }
    if (s->pos == 0) {
        key(s, b);
        return;
    }
    s->pkt[s->pos - 1] = b;
    if (++s->pos <= 6)
        return;
    s->pos = 0;

    if (s->have_seq) {
        int d = (int)s->pkt[0] - (int)s->last_seq;

        if (d < 0)
            d += 255;
        if (d > 60)
            d = 1;
        s->pending_ticks = (uint16_t)(s->pending_ticks + d);
        if (s->pending_ticks > 600)
            s->pending_ticks = 600;
    }
    s->last_seq = s->pkt[0];
    s->have_seq = 1;
    s->pad.mx = axis(s->pkt[1]);
    s->pad.my = axis(s->pkt[2]);
    s->pad.ax = axis(s->pkt[3]);
    s->pad.ay = axis(s->pkt[4]);
    s->pad.buttons = (uint8_t)(s->pkt[5] & (BTN_FIRE | BTN_DASH | BTN_START));
    s->frames_quiet = 0;
}

int in_frame_ticks(in_state_t *s)
{
    int n;

    if (s->frames_quiet >= IN_BRIDGE_TIMEOUT) {
        s->pad.mx = s->pad.my = s->pad.ax = s->pad.ay = 0;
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

void in_tick(in_state_t *s, g_input_t *out)
{
    *out = s->pad;
    if (s->kb_move_t) { out->mx = s->kb_mx; out->my = s->kb_my; s->kb_move_t--; }
    if (s->kb_aim_t)  { out->ax = s->kb_ax; out->ay = s->kb_ay; s->kb_aim_t--; }
    if (s->kb_fire_t)  { out->buttons |= BTN_FIRE;  s->kb_fire_t--; }
    if (s->kb_dash_t)  { out->buttons |= BTN_DASH;  s->kb_dash_t--; }
    if (s->kb_start_t) { out->buttons |= BTN_START; s->kb_start_t--; }
}
