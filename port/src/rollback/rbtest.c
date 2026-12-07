/**
 * rbtest.c - GE_RBTEST=T,K: proves a snapshot holds the whole simulation.
 *
 * In an online match: save the state before tick T, play on to T + K and hash
 * the state, put the snapshot back and rewind the lockstep to T, play the same
 * inputs again to T + K and hash once more. The same hash means a restore
 * brings back everything the simulation depends on and a replay reproduces it
 * bit for bit - what rollback needs. Logged as "rbtest:".
 */
#include <stdio.h>
#include <stdlib.h>
#include "gamestate.h"
#include "../net/net_core.h"
#include "../net/net_lockstep.h"

extern s32 portNetMatchActive(void);

static struct
{
    s32 phase;     /* -1 off, 0 waiting for T, 1 saved, 2 replaying, 3 done */
    s32 t, k;
    u64 first;
    GsSnapshot snap;
    GsSnapshot atEnd;   /* the state at T + K the first time */
} s = { -2 };

/* boss.c: every frame, before the game consumes this tick's input */
void portRollbackFrameStart(void)
{
    s32 tick;

    if (s.phase == -2)
    {
        const char *e = getenv("GE_RBTEST");
        s.phase = -1;
        if (e != NULL && sscanf(e, "%d,%d", &s.t, &s.k) == 2 && s.t > 0 && s.k > 0)
        {
            s.phase = 0;
        }
    }
    if (s.phase < 0 || s.phase == 3 || !portNetMatchActive())
    {
        return;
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
            return;
        }
        netLockstepRewind(s.t);
        printf("ge: rbtest: restored tick %d in %.2f ms, replaying %d ticks\n", (int) s.t, netCoreNowMs() - t0, (int) s.k);
        s.phase = 2;
    }
    else if (s.phase == 2 && tick == s.t + s.k)
    {
        const u64 again = gsHash();
        printf("ge: rbtest: replayed to tick %d hash %016llx - %s\n", (int) tick, (unsigned long long) again,
               (again == s.first) ? "IDENTICAL" : "DIFFERENT");
        if (again != s.first)
        {
            GsSnapshot now = { 0 };
            gsSave(&now);
            gsDiff(&s.atEnd, &now, 300);
            gsFree(&now);
        }
        s.phase = 3;
    }
}
