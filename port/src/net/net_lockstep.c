/**
 * net_lockstep.c - deterministic lockstep (see net_lockstep.h).
 *
 * Messages owned here:
 *   NET_MSG_FRAMES        unreliable  u32 match, u32 firstTick, u8 count, count x frame
 *                         (the sender's newest frames; each packet repeats the
 *                         previous LS_REDUNDANT - 1, so a lost one costs nothing)
 *   NET_MSG_FRAMES_RESEND reliable    same body, answering a NACK
 *   NET_MSG_FRAMES_NACK   reliable    u32 match, u32 tick: "I still lack your frame for tick"
 *
 * Rollback: a tick does not wait for the other players' frames. One that has
 * not arrived is predicted (that player's newest confirmed frame, one-shot
 * presses cleared) and the tick runs; when the real frame comes and differs
 * from the guess, the earliest such tick is flagged and port/src/rollback
 * restores the state from before it and runs the ticks again. Running ahead
 * is capped at LS_MAX_PREDICT ticks past the newest tick every player's
 * frame is in for ("confirmed"); past that the tick waits, as lockstep did.
 * GE_ROLLBACK=0 turns prediction off: plain lockstep.
 *
 * Keeping in step: guessing only stays shallow if every machine runs the same
 * tick at the same moment. Each one measures, per other player, how far its
 * tick is past the newest one that player's frames show (its "advantage":
 * the gap between the clocks plus the one-way trip) and sends it at the end
 * of NET_MSG_FRAMES (u8 count, count x s16 quarter ticks, by slot; older
 * builds ignore the bytes). Mine minus theirs, halved, is how far ahead my
 * clock really runs - the trip cancels out. The one ahead skips a tick now
 * and then (one every LS_SKIP_EVERY at most) until the two are level.
 *
 * Policy while waiting for a player's frame: ask again (NACK) every
 * LS_NACK_MS; if the player left the lobby, or nothing came for
 * LS_GIVE_UP_MS, they stand still from then on rather than hang the match.
 */
#include <stdlib.h>
#include <string.h>
#include "net_lockstep.h"
#include "net_core.h"
#include "net_game.h"
#include "net_message.h"
#include "net_session.h"   /* NET_MAX_PLAYERS */

#define LS_RING        256
#define LS_REDUNDANT   8
#define LS_NACK_MS     120.0
#define LS_GIVE_UP_MS  15000.0
#define LS_NOTICE_MS   1000.0
#define LS_MAX_PACKET  (10 + LS_REDUNDANT * NET_FRAME_WIRE_BYTES + 1 + 2 * NET_MAX_PLAYERS)
#define LS_MAX_PREDICT 12   /* ticks run ahead of the confirmed one (200 ms) */
#define LS_SYNC_EVERY  60   /* ticks between looks at the clocks */
#define LS_SKIP_EVERY  4    /* ticks at least between two skipped ones */
#define LS_SKIP_MAX    8    /* ticks skipped per look at most */

static struct
{
    s32 active;
    NetLockstepConfig cfg;
    s32 tick;                                   /* next tick to run */
    s32 current;                                /* ring index of the running tick */
    s32 localNewest;                            /* newest tick with a local frame */
    NetFrame frames[NET_MAX_PLAYERS][LS_RING];  /* real frames only */
    s32 have[NET_MAX_PLAYERS][LS_RING];         /* tick + 1 stored there, 0 = none */
    NetFrame applied[NET_MAX_PLAYERS][LS_RING]; /* what each tick ran with */
    s32 guessed[NET_MAX_PLAYERS][LS_RING];      /* tick + 1 when that was a prediction */
    s32 conf[NET_MAX_PLAYERS];                  /* every real frame up to here is in */
    s32 maxPredict;                             /* 0 = plain lockstep */
    s32 chaos;                                  /* GE_RBCHAOS: guess wrong on purpose */
    s32 chaosLook;                              /* GE_RBCHAOSLOOK: the mouse as well */
    s32 rollbackFrom;                           /* earliest tick run on a wrong guess, -1 = none */
    s32 finalSent;                              /* newest tick handed to onFinal */
    s32 epoch;                                  /* bumped by every netLockstepBegin */
    /* keeping in step */
    s32 newestFrom[NET_MAX_PLAYERS];            /* newest tick a real frame came for, -1 = none */
    f32 mine[NET_MAX_PLAYERS];                  /* my advantage over each player, smoothed (ticks) */
    f32 theirs[NET_MAX_PLAYERS];                /* each player's advantage over me, as they sent it */
    s32 theirsKnown[NET_MAX_PLAYERS];
    s32 nextSync;                               /* tick of the next look at the clocks */
    s32 skipBudget;                             /* ticks still to skip */
    s32 nextSkip;                               /* not before this tick */
    s32 skipping;
    f64 skipUntil;
    s32 dropped[NET_MAX_PLAYERS];               /* given up on: stands still */
    /* the wait for the next tick */
    s32 waitingTick;
    f64 waitStart;
    f64 lastNack;
    f64 lastNotice;
    NetLockstepStats stats;
} s;

static s32 ringOf(s32 tick)
{
    return tick % LS_RING;
}

static s32 hasFrame(s32 player, s32 tick)
{
    return s.have[player][ringOf(tick)] == tick + 1;
}

static s32 sameFrame(const NetFrame *a, const NetFrame *b)
{   /* as the wire carries them: what every machine sees */
    u8 ba[NET_FRAME_WIRE_BYTES + 8], bb[NET_FRAME_WIRE_BYTES + 8];
    NetWriter wa, wb;

    netWriterInit(&wa, ba, sizeof(ba));
    netWriterInit(&wb, bb, sizeof(bb));
    netFrameWrite(&wa, a);
    netFrameWrite(&wb, b);
    return wa.len == wb.len && memcmp(ba, bb, (size_t) wa.len) == 0;
}

static void storeFrame(s32 player, s32 tick, const NetFrame *f)
{
    const s32 k = ringOf(tick);

    s.frames[player][k] = *f;
    s.have[player][k] = tick + 1;
    while (s.have[player][ringOf(s.conf[player] + 1)] == s.conf[player] + 2)
    {
        s.conf[player]++;
    }
    if (tick < s.tick && s.guessed[player][k] == tick + 1 && !sameFrame(&s.applied[player][k], f))
    {   /* that tick ran on a guess that was wrong */
        if (s.rollbackFrom < 0 || tick < s.rollbackFrom)
        {
            s.rollbackFrom = tick;
        }
    }
}

/* the newest tick every player's real frame is in for, up to and including */
static s32 confirmedTick(void)
{
    s32 p, c = 0x7fffffff;

    for (p = 0; p < s.cfg.players; p++)
    {
        if (s.conf[p] < c)
        {
            c = s.conf[p];
        }
    }
    return c;
}

/* hand the desync check every tick whose starting state is now final: the
 * ticks before it all ran on real frames, and none waits to be run again */
static void reportFinal(void)
{
    s32 f = confirmedTick() + 1;

    if (s.rollbackFrom >= 0 && s.rollbackFrom < f)
    {
        f = s.rollbackFrom;
    }
    if (s.tick - 1 < f)
    {
        f = s.tick - 1;
    }
    if (f > s.finalSent && s.cfg.hooks.onFinal != NULL)
    {
        s.finalSent = f;
        s.cfg.hooks.onFinal(f);
    }
}

static void storeNeutral(s32 player, s32 tick)
{
    NetFrame f;
    netFrameNeutral(&f);
    storeFrame(player, tick, &f);
}

/* ---- wire ------------------------------------------------------------------------- */

static void writeFrames(NetWriter *w, u8 type, s32 first, s32 count)
{
    s32 k;
    netWriteU8(w, type);
    netWriteU32(w, s.cfg.matchId);
    netWriteU32(w, (u32) first);
    netWriteU8(w, (u8) count);
    for (k = 0; k < count; k++)
    {
        netFrameWrite(w, &s.frames[s.cfg.localSlot][ringOf(first + k)]);
    }
    if (type == NET_MSG_FRAMES)
    {   /* my advantage over each slot, quarter ticks */
        netWriteU8(w, (u8) s.cfg.players);
        for (k = 0; k < s.cfg.players; k++)
        {
            f32 q = s.mine[k] * 4.0f;
            q = (q > 32000.0f) ? 32000.0f : (q < -32000.0f) ? -32000.0f : q;
            netWriteU16(w, (u16) (s16) ((q >= 0.0f) ? q + 0.5f : q - 0.5f));
        }
    }
}

static void readFrames(s32 fromPeer, NetReader *r)
{
    const s32 slot = s.cfg.hooks.slotOfPeer(fromPeer);
    const u32 match = netReadU32(r);
    const s32 first = (s32) netReadU32(r);
    const s32 count = netReadU8(r);
    s32 k;

    if (r->failed || match != s.cfg.matchId || slot < 0 || slot >= s.cfg.players || slot == s.cfg.localSlot)
    {
        return;
    }
    for (k = 0; k < count; k++)
    {
        NetFrame f;
        const s32 t = first + k;
        netFrameRead(r, &f);
        if (r->failed)
        {
            return;
        }
        if (t > s.conf[slot] && t < s.tick + LS_RING - LS_MAX_PREDICT && !hasFrame(slot, t))
        {
            storeFrame(slot, t, &f);
        }
        if (t > s.newestFrom[slot] && t < s.tick + LS_RING)
        {
            s.newestFrom[slot] = t;
        }
    }
    if (netReaderRemaining(r) >= 1)
    {   /* their advantage over every slot: mine is mine */
        const s32 n = netReadU8(r);
        for (k = 0; k < n && k < NET_MAX_PLAYERS; k++)
        {
            const s16 q = (s16) netReadU16(r);
            if (!r->failed && k == s.cfg.localSlot)
            {
                s.theirs[slot] = (f32) q / 4.0f;
                s.theirsKnown[slot] = 1;
            }
        }
    }
}

static void answerNack(s32 fromPeer, NetReader *r)
{
    const u32 match = netReadU32(r);
    s32 t = (s32) netReadU32(r);

    if (r->failed || match != s.cfg.matchId)
    {
        return;
    }
    if (t < s.localNewest - LS_RING + LS_REDUNDANT)
    {
        t = s.localNewest - LS_RING + LS_REDUNDANT;   /* older frames are overwritten */
    }
    for (; t <= s.localNewest; t += LS_REDUNDANT)
    {
        u8 buf[LS_MAX_PACKET];
        NetWriter w;
        s32 count = s.localNewest - t + 1;
        if (count > LS_REDUNDANT)
        {
            count = LS_REDUNDANT;
        }
        netWriterInit(&w, buf, sizeof(buf));
        writeFrames(&w, NET_MSG_FRAMES_RESEND, t, count);
        netCoreSend(fromPeer, NET_CH_RELIABLE, &w);
    }
}

void netLockstepOnMessage(s32 fromPeer, u8 type, NetReader *r)
{
    if (!s.active)
    {
        return;
    }
    switch (type)
    {
        case NET_MSG_FRAMES:
        case NET_MSG_FRAMES_RESEND:
            readFrames(fromPeer, r);
            break;
        case NET_MSG_FRAMES_NACK:
            answerNack(fromPeer, r);
            break;
        default:
            break;
    }
}

/* ---- lifecycle -------------------------------------------------------------------- */

void netLockstepBegin(const NetLockstepConfig *cfg)
{
    s32 p, t;

    const s32 epoch = s.epoch;

    memset(&s, 0, sizeof(s));
    s.cfg = *cfg;
    s.epoch = epoch + 1;
    s.waitingTick = -1;
    s.rollbackFrom = -1;
    s.finalSent = 0;
    {
        const char *e = getenv("GE_ROLLBACK");
        s.maxPredict = (e != NULL && e[0] == '0') ? 0 : LS_MAX_PREDICT;
        e = getenv("GE_RBCHAOS");
        s.chaos = (e != NULL) ? (s32) strtol(e, NULL, 0) : 0;
        e = getenv("GE_RBCHAOSLOOK");
        s.chaosLook = (e != NULL && e[0] != '0');
    }
    for (p = 0; p < NET_MAX_PLAYERS; p++)
    {
        s.conf[p] = -1;
        s.newestFrom[p] = -1;
    }
    s.nextSync = LS_SYNC_EVERY;
    /* nobody has sampled input for the first `delay` ticks: they are neutral */
    for (p = 0; p < s.cfg.players; p++)
    {
        for (t = 0; t < s.cfg.inputDelay; t++)
        {
            storeNeutral(p, t);
        }
    }
    s.localNewest = s.cfg.inputDelay - 1;
    s.active = 1;
}

void netLockstepEnd(void)
{
    s.active = 0;
}

s32 netLockstepActive(void)
{
    return s.active;
}

NetLockstepStats netLockstepStats(void)
{
    s.stats.tick = s.tick;
    s.stats.players = s.cfg.players;
    return s.stats;
}

const NetFrame *netLockstepFrame(s32 player)
{
    if (!s.active || player < 0 || player >= s.cfg.players)
    {
        return NULL;
    }
    return &s.applied[player][s.current];
}

/* ---- tick admission ------------------------------------------------------------- */

static s32 firstMissing(s32 tick)
{
    s32 p;
    for (p = 0; p < s.cfg.players; p++)
    {
        if (!hasFrame(p, tick))
        {
            return p;
        }
    }
    return -1;
}

static void requestResend(s32 slot, s32 tick)
{
    const s32 peer = s.cfg.hooks.peerInSlot(slot);
    u8 buf[16];
    NetWriter w;

    if (peer == 0)
    {
        return;
    }
    netWriterInit(&w, buf, sizeof(buf));
    netWriteU8(&w, NET_MSG_FRAMES_NACK);
    netWriteU32(&w, s.cfg.matchId);
    netWriteU32(&w, (u32) tick);
    netCoreSend(peer, NET_CH_RELIABLE, &w);
}

static void giveUpOn(s32 slot)
{
    if (!s.dropped[slot])
    {
        s.dropped[slot] = 1;
        s.stats.dropped++;
        netLog("P%d stopped sending input - they stand still from now on", (int) slot + 1);
    }
}

s32 netLockstepAdmit(void)
{
    const f64 now = netCoreNowMs();
    s32 missing, p, T;

    if (!s.active)
    {
        return 1;
    }
    netCoreTick();
    for (p = 0; p < s.cfg.players; p++)
    {
        while (s.dropped[p] && s.conf[p] < s.tick + s.cfg.inputDelay)
        {   /* they stand still: neutral frames, real from here on */
            storeNeutral(p, s.conf[p] + 1);
        }
    }
    reportFinal();
    if (s.maxPredict > 0)
    {
        if (s.skipping)
        {
            if (now < s.skipUntil)
            {
                return 0;   /* this retrace runs no tick: the others catch up */
            }
            s.skipping = 0;
        }
        else if (s.skipBudget > 0 && s.tick >= s.nextSkip)
        {
            s.skipBudget--;
            s.nextSkip = s.tick + LS_SKIP_EVERY;
            s.skipping = 1;
            s.skipUntil = now + 8.0;   /* past this retrace's wait, before the next */
            s.stats.skipped++;
            return 0;
        }
    }
    if (s.tick <= confirmedTick() + s.maxPredict)
    {
        return 1;   /* every frame is in, or near enough to guess the rest */
    }
    T = confirmedTick() + 1;   /* the oldest tick still short of a frame */
    missing = firstMissing(T);
    if (missing < 0)
    {
        return 1;
    }
    if (s.waitingTick != T)
    {   /* the first retrace this tick had to wait */
        s.waitingTick = T;
        s.waitStart = now;
        s.lastNack = now;
        s.lastNotice = now;
        s.stats.stalls++;
        return 0;
    }
    if (now - s.lastNotice >= LS_NOTICE_MS)
    {   /* a wait this long is visible to the player: leave a trace */
        s.lastNotice = now;
        netLog("tick %d: waiting %.1f s for P%d's input", (int) T, (now - s.waitStart) / 1000.0, (int) missing + 1);
    }
    if (s.cfg.hooks.peerInSlot(missing) == 0 || now - s.waitStart > LS_GIVE_UP_MS)
    {
        giveUpOn(missing);
        return 0;   /* filled as neutral at the next ask */
    }
    if (now - s.lastNack > LS_NACK_MS)
    {
        s.lastNack = now;
        requestResend(missing, T);
    }
    return 0;
}

/* ---- the tick ---------------------------------------------------------------------- */

static void sendLocalFrames(s32 newest)
{
    u8 buf[LS_MAX_PACKET];
    NetWriter w;
    s32 first = newest - (LS_REDUNDANT - 1);

    if (first < 0)
    {
        first = 0;
    }
    netWriterInit(&w, buf, sizeof(buf));
    writeFrames(&w, NET_MSG_FRAMES, first, newest - first + 1);
    netCoreSend(0, NET_CH_UNRELIABLE, &w);
}

extern s32 portRollbackResimulating(void);   /* port/src/rollback/rollback.c */

/* after running tick T for real: smooth my advantage over each player, and
 * every LS_SYNC_EVERY ticks decide how many ticks to skip */
static void keepInStep(s32 T)
{
    f32 ahead = 0.0f;
    s32 p, known = 0;

    for (p = 0; p < s.cfg.players; p++)
    {
        if (p != s.cfg.localSlot && s.newestFrom[p] >= 0 && !s.dropped[p])
        {   /* their frame for t was made when they ran t - delay */
            const f32 a = (f32) (T - (s.newestFrom[p] - s.cfg.inputDelay));
            s.mine[p] += (a - s.mine[p]) * 0.1f;
            if (s.theirsKnown[p])
            {
                const f32 d = (s.mine[p] - s.theirs[p]) * 0.5f;
                if (!known || d > ahead)
                {
                    ahead = d;
                }
                known = 1;
            }
        }
    }
    s.stats.ahead = ahead;
    if (T >= s.nextSync)
    {
        s.nextSync = T + LS_SYNC_EVERY;
        if (known && s.maxPredict > 0 && ahead >= 1.0f)
        {
            s.skipBudget = (ahead > (f32) LS_SKIP_MAX) ? LS_SKIP_MAX : (s32) ahead;
        }
    }
}

s32 netLockstepPlayback(void *samples, s32 lastSample)
{
    const s32 T = s.tick;
    const s32 index = (lastSample + 1) % netGameSampleRingSize();
    s32 p;

    if (!s.active)
    {
        return lastSample;
    }

    /* this machine's input for T + delay, and our newest frames to everyone */
    {
        NetFrame mine;
        const s32 lt = T + s.cfg.inputDelay;
        if (hasFrame(s.cfg.localSlot, lt))
        {   /* a re-run after a rollback: this tick's input was sampled and
             * sent already, and every machine must see that one */
        }
        else
        {
            netGameSampleLocalInput(s.cfg.localSlot, &mine);
            storeFrame(s.cfg.localSlot, lt, &mine);
            if (lt > s.localNewest)
            {
                s.localNewest = lt;
            }
        }
        if (!portRollbackResimulating())
        {   /* a re-run sends nothing: its frames went out the first time */
            sendLocalFrames(s.localNewest);
        }
    }

    /* every player's frame for T: the real one, or a guess - their newest
     * real frame, held, without its one-shot presses */
    s.current = ringOf(T);
    for (p = 0; p < s.cfg.players; p++)
    {
        if (hasFrame(p, T))
        {
            s.applied[p][s.current] = s.frames[p][s.current];
            s.guessed[p][s.current] = 0;
        }
        else
        {
            NetFrame guess;
            if (s.conf[p] >= 0)
            {
                guess = s.frames[p][ringOf(s.conf[p])];
                guess.actionsPressed = 0;
                /* mouse look is a movement per tick, not a held level: held, it
                 * turned the player on by the same amount every guessed tick
                 * (6-12 of them across the Atlantic), and every correction
                 * snapped them back */
                guess.lookX = 0.0f;
                guess.lookY = 0.0f;
                guess.yaw = 0.0f;
                guess.pitch = 0.0f;
            }
            else
            {
                netFrameNeutral(&guess);
            }
            if (s.chaos)
            {   /* GE_RBCHAOS: a guess that is wrong on purpose, so nearly every
                 * tick is put right - a stress test of rollback */
                const u32 h = (u32) T * 2654435761u ^ (u32) (p + 1) * 40503u;
                if (s.chaos != 2)   /* GE_RBCHAOS=2: the stick only */
                {
                    guess.buttons = (u16) ((h >> 7) & ((s.chaos > 2) ? (u32) s.chaos : 0xffffu));   /* >2: a button mask */
                }
                guess.stickX = (s8) (h >> 3);
                guess.stickY = (s8) (h >> 11);
                if (s.chaosLook)
                {   /* GE_RBCHAOSLOOK=1: the mouse too */
                    guess.lookX = (f32) (s8) (h >> 15) * 0.25f;
                    guess.lookY = (f32) (s8) (h >> 19) * 0.25f;
                    guess.yaw = (f32) (s8) (h >> 15) * 0.05f;
                    guess.pitch = (f32) (s8) (h >> 19) * 0.05f;
                }
            }
            s.applied[p][s.current] = guess;
            s.guessed[p][s.current] = T + 1;
            if (!portRollbackResimulating())
            {
                s.stats.predicted++;
            }
        }
    }

    if (s.cfg.hooks.onTick != NULL)
    {
        s.cfg.hooks.onTick(T);
    }

    for (p = 0; p < 4; p++)
    {
        if (p < s.cfg.players)
        {
            netGameApplyFrame(samples, index, p, &s.applied[p][s.current]);
        }
        else
        {
            netGameClearPad(samples, index, p);
        }
    }
    s.tick = T + 1;
    reportFinal();
    if (!portRollbackResimulating())
    {
        keepInStep(T);
    }
    if (s.tick == 60)
    {
        netLog("lockstep running (first second simulated)");
    }
    return index;
}

s32 netLockstepTick(void)
{
    return s.tick;
}

void netLockstepRewind(s32 tick)
{
    if (s.active && tick >= 0 && tick <= s.tick && s.tick - tick < LS_RING - LS_MAX_PREDICT)
    {
        s.tick = tick;
        s.waitingTick = -1;
    }
}

s32 netLockstepConfirmed(void)
{
    return s.active ? confirmedTick() : -1;
}

s32 netLockstepGuesses(s32 tick)
{
    return s.active && firstMissing(tick) >= 0;
}

s32 netLockstepRollbackFrom(void)
{
    return s.active ? s.rollbackFrom : -1;
}

void netLockstepRollbackDone(s32 resimulated)
{
    s.rollbackFrom = -1;
    s.stats.rollbacks++;
    s.stats.rolledTicks += resimulated;
    if (resimulated > s.stats.deepest)
    {
        s.stats.deepest = resimulated;
    }
}

s32 netLockstepEpoch(void)
{
    return s.epoch;
}

s32 netLockstepWaiting(s32 *slot, f64 *ms)
{
    s32 missing;

    if (!s.active || s.waitingTick != confirmedTick() + 1 || s.tick <= confirmedTick() + s.maxPredict)
    {
        return 0;
    }
    missing = firstMissing(s.waitingTick);
    if (missing < 0)
    {
        return 0;
    }
    *slot = missing;
    *ms = netCoreNowMs() - s.waitStart;
    return 1;
}