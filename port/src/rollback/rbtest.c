/**
 * rbtest.c - GE_RBTEST=T,K: proves a snapshot holds the whole simulation.
 *
 * In an online match: save the state before tick T, play on to T + K and hash
 * the state, put the snapshot back and rewind the lockstep to T, play the same
 * inputs again to T + K and hash once more. The same hash means a restore
 * brings back everything the simulation depends on and a replay reproduces it
 * bit for bit - what rollback needs. Logged as "rbtest:".
 *
 * GE_RBTEST=T,K,1 replays the K ticks at once, inside the frame at T + K
 * (rbResimulate), the way a rollback does, and logs how long that took.
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <memp.h>
#include "gamestate.h"
#include "rollback.h"
#include "../net/net_core.h"
#include "../net/net_lockstep.h"

extern s32 portNetMatchActive(void);

/* dyn.c's display-list pair and boss.c's re-run scratch: memory a frame builds
 * and drops, so a pointer into any of it means "this frame's matrix" */
static s32 inFrameMemory(u32 v)
{
    extern u8 *g_GfxBuffers[3];
    extern u8 *g_VtxBuffers[3];
    extern void portBossSimScratch(u8 **p, u32 *n);
    const u8 *q = (const u8 *) (uintptr_t) v;
    u8 *sp;
    u32 sn;

    portBossSimScratch(&sp, &sn);
    extern s32 portDynFrameMemory(const void *p);   /* dyn.c: the pair or the online ring */
    (void) g_GfxBuffers;
    (void) g_VtxBuffers;
    return portDynFrameMemory(q) || (sp != NULL && q >= sp && q < sp + sn);
}

/* a word the game keeps that means the same in both: two pointers into a
 * frame's display lists, or two sound handles (one may be NULL) */
static s32 sameMeaning(u32 wa, u32 wb)
{
    return (inFrameMemory(wa) && inFrameMemory(wb))
        || (rbIsSoundHandle((const void *) (uintptr_t) wa) && rbIsSoundHandle((const void *) (uintptr_t) wb));
}

static struct
{
    s32 phase;     /* -1 off, 0 waiting for T, 1 saved, 2 replaying, 3 done */
    s32 t, k, inl;
    u64 first;
    GsSnapshot snap;
    GsSnapshot atEnd;   /* the state at T + K the first time */
} s = { -2 };

/* rollback.c, every frame start: 1 while the test is on (the rollback itself
 * then stays out of the way) */
s32 rbTestFrameStart(void)
{
    s32 tick;

    if (s.phase == -2)
    {
        const char *e = getenv("GE_RBTEST");
        s.phase = -1;
        if (e != NULL && sscanf(e, "%d,%d,%d", &s.t, &s.k, &s.inl) >= 2 && s.t > 0 && s.k > 0)
        {
            s.phase = 0;
        }
    }
    if (s.phase < 0)
    {
        return 0;
    }
    if (s.phase == 3 || !portNetMatchActive())
    {
        return 1;
    }
    tick = netLockstepTick();
    if (s.phase == 0 && tick == s.t)
    {
        const f64 t0 = netCoreNowMs();
        const u32 size = gsSave(&s.snap);
        printf("ge: rbtest: saved tick %d: %u KB in %.2f ms\n", (int) tick, size / 1024, netCoreNowMs() - t0);
        s.phase = 1;
    }
    else if (s.phase == 1 && tick == s.t + s.k)
    {
        f64 t0 = netCoreNowMs();
        s.first = gsHash();
        gsSave(&s.atEnd);
        printf("ge: rbtest: tick %d hash %016llx (%.2f ms)\n", (int) tick, (unsigned long long) s.first, netCoreNowMs() - t0);
        t0 = netCoreNowMs();
        if (!gsRestore(&s.snap))
        {
            printf("ge: rbtest: restore refused\n");
            s.phase = 3;
            return 1;
        }
        netLockstepRewind(s.t);
        printf("ge: rbtest: restored tick %d in %.2f ms, replaying %d ticks\n", (int) s.t, netCoreNowMs() - t0, (int) s.k);
        s.phase = 2;
        if (s.inl)
        {
            t0 = netCoreNowMs();
            rbResimulate(s.k);
            printf("ge: rbtest: re-ran %d ticks in one frame: %.2f ms (%.3f ms a tick)\n", (int) s.k,
                   netCoreNowMs() - t0, (netCoreNowMs() - t0) / s.k);
            tick = netLockstepTick();
        }
        else
        {
            return 1;   /* the replay comes back to T + K in later frames */
        }
    }
    if (s.phase == 2 && tick == s.t + s.k)
    {
        const u64 again = gsHash();
        printf("ge: rbtest: replayed to tick %d hash %016llx - %s\n", (int) tick, (unsigned long long) again,
               (again == s.first) ? "IDENTICAL" : "DIFFERENT");
        if (again != s.first)
        {
            GsSnapshot now = { 0 };
            gsSave(&now);
            const u32 left = gsDiff(&s.atEnd, &now, 300, sameMeaning);
            printf("ge: rbtest: %s\n", (left == 0) ? "SAME apart from display-list pointers and sound handles"
                                                   : "the simulation differs");
            {
                extern MemoryPool g_mempPools[MEMPOOL_COUNT];
                extern void *g_playerPointers[4];
                s32 i;
                for (i = 0; i < 4; i++)
                {
                    printf("ge: rbtest: player %d at %08x\n", (int) i, (unsigned) (uintptr_t) g_playerPointers[i]);
                }
                for (i = 0; i < MEMPOOL_COUNT; i++)
                {
                    printf("ge: rbtest: pool %d %08x..%08x (end %08x)\n", (int) i, (unsigned) (uintptr_t) g_mempPools[i].start,
                           (unsigned) (uintptr_t) g_mempPools[i].pos, (unsigned) (uintptr_t) g_mempPools[i].end);
                }
            }
            gsFree(&now);
        }
        s.phase = 3;
    }
    return 1;
}
