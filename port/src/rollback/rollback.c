/**
 * rollback.c - put wrong guesses right (see rollback.h).
 *
 * The lockstep runs a tick on a guess when a player's frame is late
 * (net_lockstep.c). The state at the start of every tick that runs on a guess
 * is saved, in a ring as deep as the lockstep may run ahead. When a real
 * frame shows a guess was wrong, the next frame start puts back the state
 * from the start of that tick and runs every tick since again, inside that
 * frame, on the real frames that are in and fresh guesses for the rest -
 * saving again each tick that still has to guess.
 */
#include <stdio.h>
#include <stdlib.h>
#include "rollback.h"
#include "gamestate.h"
#include "../net/net_core.h"
#include "../net/net_lockstep.h"

extern void portBossSimTick(void);   /* boss.c */
extern s32 portNetMatchActive(void);
extern s32 rbTestFrameStart(void);   /* rbtest.c: 1 while GE_RBTEST drives */

static s32 sResimulating;
static u8 *sSndStates;
static u32 sSndStatesSize;

#define RB_SLOTS 16   /* > LS_MAX_PREDICT (net_lockstep.c) */

static struct
{
    GsSnapshot state;
    s32 tick;    /* the state at the start of this tick, -1 = none */
    s32 epoch;   /* in this match */
} sSaved[RB_SLOTS];
static s32 sSavedInit;

static s32 slotOf(s32 tick)
{
    return tick % RB_SLOTS;
}

/* snd.c, once: where the sound handles the game keeps point */
void portSndStateBlock(void *p, u32 n)
{
    sSndStates = (u8 *) p;
    sSndStatesSize = n;
}

s32 rbIsSoundHandle(const void *p)
{
    const u8 *q = (const u8 *) p;
    return q == NULL || (sSndStates != NULL && q >= sSndStates && q < sSndStates + sSndStatesSize);
}

s32 portRollbackResimulating(void)
{
    return sResimulating;
}

/* the tick about to run: if it guesses, it may have to run again - keep the
 * state it starts from */
static void saveIfGuessing(void)
{
    const s32 tick = netLockstepTick();
    s32 i;

    if (!sSavedInit)
    {
        for (i = 0; i < RB_SLOTS; i++)
        {
            sSaved[i].tick = -1;
        }
        sSavedInit = 1;
    }
    if (netLockstepGuesses(tick))
    {
        const s32 k = slotOf(tick);
        sSaved[k].tick = (gsSave(&sSaved[k].state) != 0) ? tick : -1;
        sSaved[k].epoch = netLockstepEpoch();
    }
}

static const GsSnapshot *savedAt(s32 tick)
{
    const s32 k = slotOf(tick);
    return (sSavedInit && sSaved[k].tick == tick && sSaved[k].epoch == netLockstepEpoch()) ? &sSaved[k].state : NULL;
}

void rbResimulate(s32 ticks)
{
    sResimulating = 1;
    while (ticks-- > 0)
    {
        saveIfGuessing();
        portBossSimTick();
    }
    sResimulating = 0;
}

/* GE_RBLOG=1: a line per rollback */
static s32 rbLog(void)
{
    static s32 on = -1;
    if (on < 0)
    {
        const char *e = getenv("GE_RBLOG");
        on = (e != NULL && e[0] != '0');
    }
    return on;
}

/* boss.c: every frame, before the game consumes this tick's input */
void portRollbackFrameStart(void)
{
    s32 wrong, now;

    if (rbTestFrameStart() || !portNetMatchActive() || !netLockstepActive())
    {
        return;
    }
    wrong = netLockstepRollbackFrom();
    if (wrong >= 0)
    {
        now = netLockstepTick();
        const GsSnapshot *at = savedAt(wrong);
        if (at != NULL && wrong < now)
        {
            const f64 t0 = netCoreNowMs();
            const s32 from = wrong;

            gsRestore(at);
            netLockstepRewind(from);
            rbResimulate(now - from);
            netLockstepRollbackDone(now - from);
            if (rbLog())
            {
                printf("ge: rollback: tick %d guessed wrong; ran %d ticks again from %d in %.2f ms\n", (int) wrong,
                       (int) (now - from), (int) from, netCoreNowMs() - t0);
            }
        }
        else
        {   /* should not happen: every guessed tick was saved */
            printf("ge: rollback: no state to go back to for tick %d - this machine may desync\n", (int) wrong);
            netLockstepRollbackDone(0);
        }
    }
    saveIfGuessing();
}
