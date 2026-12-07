/**
 * rollback.c - re-run the simulation after a restore (see rollback.h).
 */
#include "rollback.h"

extern void portBossSimTick(void);   /* boss.c */

static s32 sResimulating;
static u8 *sSndStates;
static u32 sSndStatesSize;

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

void rbResimulate(s32 ticks)
{
    sResimulating = 1;
    while (ticks-- > 0)
    {
        portBossSimTick();
    }
    sResimulating = 0;
}
