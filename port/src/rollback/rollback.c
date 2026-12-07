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

/* ---- sounds ----------------------------------------------------------------
 * Every sound a simulation tick starts is noted with that tick. When a rollback
 * runs ticks again, the notes from then on are unmatched; a re-run asking for
 * a noted sound (same tick, bank and index) gets the one already playing
 * back (portSndReown), not a second copy; one with no note is new to the
 * corrected run and plays; once the re-run is through, a note nobody asked
 * for again is a sound that run never made: it stops. */
#define RB_SOUNDS 256

extern s32 portSndStillPlays(void *state, void *sound);   /* snd.c */
extern void portSndReown(void *state, void *owner);
extern void portSndStop(void *state);

static struct
{
    s32 tick;     /* -1 = free */
    s32 epoch;
    void *bank;
    s32 index;
    void *owner;
    void *state;
    void *sound;
    s32 matched;  /* asked for again by the run in progress */
} sSounds[RB_SOUNDS];
static s32 sSoundNext;
static s32 sSoundsInit;
static s32 sInSimTick;
static s32 sSoundsAgain, sSoundsNew, sSoundsStopped;   /* GE_RBLOG */

/* boss.c: a simulation tick runs (sounds it starts belong to that tick) */
void portRollbackSimTick(s32 on)
{
    sInSimTick = on;
}

static s32 noting(void)
{
    if (!sSoundsInit)
    {
        s32 i;
        for (i = 0; i < RB_SOUNDS; i++)
        {
            sSounds[i].tick = -1;
        }
        sSoundsInit = 1;
    }
    return sInSimTick && portNetMatchActive() && netLockstepActive();
}

void portRbSoundStarted(void *bank, s32 index, void *owner, void *state, void *sound)
{
    s32 k;

    if (!noting())
    {
        return;
    }
    k = sSoundNext;
    sSoundNext = (sSoundNext + 1) % RB_SOUNDS;
    sSounds[k].tick = netLockstepTick() - 1;
    sSounds[k].epoch = netLockstepEpoch();
    sSounds[k].bank = bank;
    sSounds[k].index = index;
    sSounds[k].owner = owner;
    sSounds[k].state = state;
    sSounds[k].sound = sound;
    sSounds[k].matched = 1;   /* the run that started it */
    if (sResimulating)
    {
        sSoundsNew++;
    }
}

s32 portRbSoundAgain(void *bank, s32 index, void *owner, void **again)
{
    const s32 tick = netLockstepTick() - 1;
    s32 i;

    if (!sResimulating || !noting())
    {
        return 0;
    }
    for (i = 0; i < RB_SOUNDS; i++)
    {
        if (sSounds[i].tick == tick && !sSounds[i].matched && sSounds[i].bank == bank && sSounds[i].index == index
            && sSounds[i].epoch == netLockstepEpoch())
        {
            sSounds[i].matched = 1;
            sSoundsAgain++;
            if (portSndStillPlays(sSounds[i].state, sSounds[i].sound))
            {
                sSounds[i].owner = owner;
                portSndReown(sSounds[i].state, owner);
                *again = sSounds[i].state;
            }
            else
            {   /* it played once and is over: not again */
                *again = NULL;
                if (owner != NULL)
                {
                    *(void **) owner = NULL;
                }
            }
            return 1;
        }
    }
    return 0;
}

/* a rollback from tick `from`: the notes since are open to be asked for again */
static void soundsReopen(s32 from)
{
    s32 i;
    noting();
    for (i = 0; i < RB_SOUNDS; i++)
    {
        if (sSounds[i].tick >= from)
        {
            sSounds[i].matched = 0;
        }
    }
}

/* the re-run is through: what nobody asked for again never happened */
static void soundsSettle(s32 from)
{
    s32 i;
    for (i = 0; i < RB_SOUNDS; i++)
    {
        if (sSounds[i].tick >= from && !sSounds[i].matched)
        {
            if (sSounds[i].epoch == netLockstepEpoch() && portSndStillPlays(sSounds[i].state, sSounds[i].sound))
            {
                portSndStop(sSounds[i].state);
                sSoundsStopped++;
            }
            sSounds[i].tick = -1;
        }
    }
}

/* ---- music: the mission state whose music was last heard (mp_music.c) ---- */
static s32 sMissionHeard = -1;
extern void portMissionMusicSettle(void);

void portRbMissionHeard(s32 state)
{
    sMissionHeard = state;
}

s32 portRbMissionHeardGet(void)
{
    return sMissionHeard;
}

/* a stage change the simulation asked for on a tick not yet confirmed */
static s32 sHeldStage;
static s32 sHeldTick = -1;
static s32 sHeldEpoch;

extern void portBossApplyStage(s32 stage);   /* boss.c */

s32 portRollbackHoldStage(s32 stage)
{
    s32 ran;

    if (!portNetMatchActive() || !netLockstepActive())
    {
        return 0;
    }
    ran = netLockstepTick() - 1;   /* the tick running now (its input is consumed) */
    if (ran <= netLockstepConfirmed())
    {
        return 0;   /* every frame it ran on was real: final */
    }
    if (sHeldTick < 0 || sHeldEpoch != netLockstepEpoch() || ran < sHeldTick)
    {
        sHeldStage = stage;
        sHeldTick = ran;
        sHeldEpoch = netLockstepEpoch();
    }
    return 1;
}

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
            if (sHeldTick >= from)
            {   /* asked for on a tick that runs again: it asks again if it still holds */
                sHeldTick = -1;
            }
            soundsReopen(from);
            rbResimulate(now - from);
            soundsSettle(from);
            portMissionMusicSettle();
            netLockstepRollbackDone(now - from);
            if (rbLog())
            {
                printf("ge: rollback: tick %d guessed wrong; ran %d ticks again from %d in %.2f ms (sounds so far: %d kept, %d new, %d stopped)\n",
                       (int) wrong, (int) (now - from), (int) from, netCoreNowMs() - t0, (int) sSoundsAgain,
                       (int) sSoundsNew, (int) sSoundsStopped);
            }
        }
        else
        {   /* should not happen: every guessed tick was saved */
            printf("ge: rollback: no state to go back to for tick %d - this machine may desync\n", (int) wrong);
            netLockstepRollbackDone(0);
        }
    }
    if (sHeldTick >= 0)
    {
        if (sHeldEpoch != netLockstepEpoch())
        {
            sHeldTick = -1;
        }
        else if (sHeldTick <= netLockstepConfirmed())
        {
            if (rbLog())
            {
                printf("ge: rollback: tick %d confirmed - the stage change it asked for goes ahead\n", (int) sHeldTick);
            }
            sHeldTick = -1;
            portBossApplyStage(sHeldStage);
        }
    }
    saveIfGuessing();
}
