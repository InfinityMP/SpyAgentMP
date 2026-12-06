/**
 * net_frame.h - one player's input for one tick, and its wire format.
 *
 * A frame holds everything the simulation reads from a player's devices, so
 * that every machine can run that player's tick identically:
 *   - the N64 pad (buttons, stick),
 *   - the port's digital move (keyboard / D-pad walking),
 *   - mouse look, as the already-scaled values gameplay consumes,
 *   - the port actions (joy_port.c): keys down, one-shot presses, and the
 *     per-player options gameplay reads.
 */
#ifndef NET_FRAME_H
#define NET_FRAME_H

#include <ultra64.h>
#include "net_codec.h"

#define NET_FRAME_WIRE_BYTES 37

typedef struct NetFrame
{
    u16 buttons;        /* N64 pad */
    s8  stickX, stickY;
    s8  moveX, moveY;   /* digital move: -1 / 0 / +1 */
    u8  mouseDirect;    /* 1 = yaw / pitch are used, 0 = lookX / lookY */
    f32 lookX, lookY;   /* mouse look, rate mode */
    f32 yaw, pitch;     /* mouse look, direct mode (degrees) */
    f32 aimScale;       /* aim-mode crosshair speed multiplier */
    u32 actionsHeld;    /* port actions down this tick (bit per action) */
    u32 actionsPressed; /* one-shot presses this tick */
    u16 actionOptions;  /* packed per-player options (joy_port.c) */
} NetFrame;

/** A frame with nothing pressed: what a player who has not sent one does. */
void netFrameNeutral(NetFrame *f);

void netFrameWrite(NetWriter *w, const NetFrame *f);
void netFrameRead(NetReader *r, NetFrame *f);

#endif /* NET_FRAME_H */
