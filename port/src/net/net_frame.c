/**
 * net_frame.c - NetFrame helpers and wire format (see net_frame.h).
 *
 * Wire layout, NET_FRAME_WIRE_BYTES bytes, little-endian:
 *   u16 buttons, s8 stickX, s8 stickY, s8 moveX, s8 moveY, u8 mouseDirect,
 *   f32 lookX, f32 lookY, f32 yaw, f32 pitch, f32 aimScale,
 *   u32 actionsHeld, u32 actionsPressed, u16 actionOptions
 */
#include <string.h>
#include "net_frame.h"

void netFrameNeutral(NetFrame *f)
{
    memset(f, 0, sizeof(*f));
    f->aimScale = 1.0f;
}

void netFrameWrite(NetWriter *w, const NetFrame *f)
{
    netWriteU16(w, f->buttons);
    netWriteU8(w, (u8) f->stickX);
    netWriteU8(w, (u8) f->stickY);
    netWriteU8(w, (u8) f->moveX);
    netWriteU8(w, (u8) f->moveY);
    netWriteU8(w, f->mouseDirect);
    netWriteF32(w, f->lookX);
    netWriteF32(w, f->lookY);
    netWriteF32(w, f->yaw);
    netWriteF32(w, f->pitch);
    netWriteF32(w, f->aimScale);
    netWriteU32(w, f->actionsHeld);
    netWriteU32(w, f->actionsPressed);
    netWriteU16(w, f->actionOptions);
}

void netFrameRead(NetReader *r, NetFrame *f)
{
    f->buttons = netReadU16(r);
    f->stickX = (s8) netReadU8(r);
    f->stickY = (s8) netReadU8(r);
    f->moveX = (s8) netReadU8(r);
    f->moveY = (s8) netReadU8(r);
    f->mouseDirect = netReadU8(r);
    f->lookX = netReadF32(r);
    f->lookY = netReadF32(r);
    f->yaw = netReadF32(r);
    f->pitch = netReadF32(r);
    f->aimScale = netReadF32(r);
    f->actionsHeld = netReadU32(r);
    f->actionsPressed = netReadU32(r);
    f->actionOptions = netReadU16(r);
}
