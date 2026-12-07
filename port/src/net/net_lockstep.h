/**
 * net_lockstep.h - deterministic lockstep over input frames.
 *
 * Every machine simulates every player. Tick T only runs once every player's
 * frame for T is here (netLockstepAdmit, asked by the main loop before it
 * starts a tick). While it runs, the playback hook samples this machine's
 * input into the frame for T + delay, sends its newest frames to everyone,
 * and hands the game every player's frame for T.
 *
 * Collaborators are injected (NetLockstepHooks) so this module knows nothing
 * of the lobby, the game or the transport's ids beyond what it is told.
 */
#ifndef NET_LOCKSTEP_H
#define NET_LOCKSTEP_H

#include <ultra64.h>
#include "net_codec.h"
#include "net_frame.h"

typedef struct NetLockstepHooks
{
    s32  (*slotOfPeer)(s32 peer);          /* -1 = not a player */
    s32  (*peerInSlot)(s32 slot);          /* 0 = nobody there any more */
    void (*onTick)(s32 tick);              /* once per tick, before its frames are applied */
} NetLockstepHooks;

typedef struct NetLockstepConfig
{
    u32 matchId;
    s32 players;
    s32 localSlot;
    s32 inputDelay;                         /* ticks */
    NetLockstepHooks hooks;
} NetLockstepConfig;

typedef struct NetLockstepStats
{
    s32 tick;        /* the next tick to run */
    s32 stalls;      /* ticks that had to wait for a frame */
    s32 dropped;     /* players given up on */
} NetLockstepStats;

void netLockstepBegin(const NetLockstepConfig *cfg);
void netLockstepEnd(void);
s32  netLockstepActive(void);

/** Main loop, before each tick: 1 = run it now, 0 = ask again next retrace. */
s32  netLockstepAdmit(void);
/** 1 while the next tick waits for a player: their slot, and for how long (ms). */
s32  netLockstepWaiting(s32 *slot, f64 *ms);

/** The game's controller hook (installed by net_match.c). */
s32  netLockstepPlayback(void *samples, s32 lastSample);

/** Player `player`'s frame for the tick being simulated. */
const NetFrame *netLockstepFrame(s32 player);

NetLockstepStats netLockstepStats(void);

/** The next tick to run. */
s32  netLockstepTick(void);

/** Run again from 	ick (a rollback restored the state before it): every
 *  frame from there is still stored, and local frames already sent stay. */
void netLockstepRewind(s32 tick);

/** NET_MSG_FRAMES / NET_MSG_FRAMES_RESEND / NET_MSG_FRAMES_NACK */
void netLockstepOnMessage(s32 fromPeer, u8 type, NetReader *r);

#endif /* NET_LOCKSTEP_H */
