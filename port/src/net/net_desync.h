/**
 * net_desync.h - detects machines whose simulations diverged.
 *
 * Every NET_DESYNC_EVERY ticks each machine fingerprints its game state
 * (net_game.c) and sends it to the others, who compare it with their own for
 * the same tick, whichever arrives first. A mismatch is reported, never
 * silent: lockstep relies on every machine computing exactly the same thing.
 */
#ifndef NET_DESYNC_H
#define NET_DESYNC_H

#include <ultra64.h>
#include "net_codec.h"

#define NET_DESYNC_EVERY 30   /* ticks (half a second) */

void netDesyncBegin(u32 matchId, s32 players, s32 localSlot);
void netDesyncEnd(void);

/** Once per tick, before it runs (the state is the result of ticks < tick). */
/** Every time a tick runs (again after a rollback): note its fingerprint. */
void netDesyncOnTick(s32 tick);
/** The state at the start of every tick up to here is final: send what was noted. */
void netDesyncOnFinal(s32 tick);

/** NET_MSG_STATE_HASH */
void netDesyncOnMessage(s32 fromPeer, NetReader *r);

s32  netDesyncCount(void);

#endif /* NET_DESYNC_H */
