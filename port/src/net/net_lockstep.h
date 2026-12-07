/**
 * net_lockstep.h - deterministic lockstep over input frames.
 *
 * Every machine simulates every player. Tick T runs once every player's frame
 * for T is here, or with a guess for the missing ones while the confirmed run
 * is less than LS_MAX_PREDICT ticks behind (netLockstepAdmit, asked by the
 * main loop before it starts a tick; rollback: net_lockstep.c). While it runs, the playback hook samples this machine's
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
    void (*onTick)(s32 tick);              /* every time a tick runs (again after a rollback), before its frames apply */
    void (*onFinal)(s32 tick);             /* the state at the start of every tick up to here is final */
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
    s32 predicted;   /* player-ticks run on a guess */
    s32 rollbacks;   /* wrong guesses put right */
    s32 rolledTicks; /* ticks run again for them */
    s32 deepest;     /* most ticks one rollback ran again */
    s32 skipped;     /* ticks skipped to let the others catch up */
    f32 ahead;       /* how far my clock runs ahead of the slowest player's (ticks) */
    s32 players;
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

/** Run again from tick (a rollback restored the state from before it): the
 *  real frames stay, guesses are made afresh, local frames already sent stay. */
void netLockstepRewind(s32 tick);

/** The newest tick every player's real frame is in for (-1: none yet). */
s32  netLockstepConfirmed(void);

/** 1 if tick would run on a guess for some player's frame. */
s32  netLockstepGuesses(s32 tick);

/** The earliest tick that ran on a wrong guess (-1: none): roll back to it.
 *  netLockstepRollbackDone clears it once the ticks have run again. */
s32  netLockstepRollbackFrom(void);
void netLockstepRollbackDone(s32 resimulated);

/** Changes with every match: snapshots from another one are worthless. */
s32  netLockstepEpoch(void);

/** NET_MSG_FRAMES / NET_MSG_FRAMES_RESEND / NET_MSG_FRAMES_NACK */
void netLockstepOnMessage(s32 fromPeer, u8 type, NetReader *r);

#endif /* NET_LOCKSTEP_H */
