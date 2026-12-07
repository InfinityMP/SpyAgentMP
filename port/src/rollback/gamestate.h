/**
 * gamestate.h - save and restore the whole simulation, for rollback netcode.
 *
 * The simulation's state is:
 *   - the game's own globals: every src/ object between gs_begin.c and gs_end.c
 *     on the link line (CMakeLists.txt), .data and .bss each one block;
 *   - the memp pools' used part of the arena (the level, props, characters).
 * The machine around the game (threads, scheduler, main loop, framebuffer,
 * audio) is linked outside the markers, and the display-list buffers (one may
 * still be on screen) are skipped, so a restore never touches them.
 */
#ifndef GAMESTATE_H
#define GAMESTATE_H

#include <ultra64.h>

typedef struct GsSnapshot
{
    u8 *buf;      /* owned: grown as needed */
    u32 cap;
    u32 len;      /* bytes used, header included */
} GsSnapshot;

/** Copy the simulation into `snap`. Returns its size, 0 on failure. */
u32  gsSave(GsSnapshot *snap);

/** Put a snapshot back. Returns 0 if it does not fit this stage. */
s32  gsRestore(const GsSnapshot *snap);

void gsFree(GsSnapshot *snap);

/** Hash of the live simulation state (the same bytes gsSave copies). */
u64  gsHash(void);

/** Log where two snapshots of the same layout differ (address, length), up to
 *  max ranges: what a replay failed to reproduce. A 4-byte word that differs
 *  is let pass when same(word in a, word in b) says the two mean the same (a
 *  pointer into one frame's display list or another's). Returns the bytes
 *  that differ. */
u32  gsDiff(const GsSnapshot *a, const GsSnapshot *b, s32 max, s32 (*same)(u32 wa, u32 wb));

/** Bytes a snapshot takes right now. */
u32  gsSize(void);

#endif /* GAMESTATE_H */
