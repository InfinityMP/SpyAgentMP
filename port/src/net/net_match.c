/**
 * net_match.c - match start and lifecycle (see net_match.h).
 *
 * Message owned here (reliable, host -> all):
 *   NET_MSG_MATCH_START  u32 match, u64 seed, u16 length, length bytes of packed settings
 * Reliable, any -> all:
 *   NET_MSG_MATCH_END    u32 match: the sender left it, so it ends for everyone
 */
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "net_match.h"
#include "net_core.h"
#include "net_desync.h"
#include "net_game.h"
#include "net_lockstep.h"
#include "net_message.h"
#include "net_session.h"

/* INPUT DELAY: how far ahead each machine sends its input, as TIME. A match
 * steps exactly one field per tick (frametiming.c waitForNextFrame), so it is
 * converted at MATCH_TICK_HZ whatever the machine's own tick rate: 55 ms = 4
 * ticks (67 ms; it was 3, 50 ms, which home networks and 5G miss more often).
 * The HOST picks it and sends it in the match start, because every machine
 * must use the same delay (netLockstepBegin pre-fills the first `delay` ticks
 * for everyone). */
#define MATCH_TICK_HZ 60
#define MATCH_INPUT_DELAY_MS 55
#define MATCH_INPUT_DELAY_MIN 2
#define MATCH_INPUT_DELAY_MAX 30
/* With rollback (net_lockstep.c) a late frame is guessed, not waited for, so
 * the delay only has to hide the usual few ms of jitter: 2 ticks (33 ms) of
 * input lag for everyone, whatever the round trips. */
#define MATCH_ROLLBACK_DELAY 2

extern OSTime osGetTime(void);

static struct
{
    u32 matchId;
    u64 seed;
    u8 start[NET_MATCH_START_MAX];
    s32 startLength;     /* > 0: a start waiting for the menus */
    s32 armed;           /* the menus took it: begin at the match's stage load */
    s32 inputDelay;      /* ticks, from the host's start (0 = none yet) */
    s32 endPending;      /* the match was ended (by us or a peer): its stage should go */
} s;

/* The host's pick, in match ticks (rounded up): MATCH_INPUT_DELAY_MS, or more
 * when the lobby's links are slow. Guests reach each other through the host,
 * so the slowest path is the two slowest guests' round trips added; input must
 * cross it one way, with room for jitter. A relayed link (Beholder's relay,
 * ~2x the direct round trip) lands at 6-7 ticks instead of stalling at 4.
 * GE_NETDELAY=<ticks> overrides it (testing high-latency links). */
static s32 inputDelay(void)
{
    const char *e = getenv("GE_NETDELAY");
    const s32 v = (e != NULL) ? atoi(e) : 0;
    s32 rtt1 = 0, rtt2 = 0, slot, ms, d;

    if (v > 0 && v < 60)
    {
        return v;
    }
    {
        const char *rb = getenv("GE_ROLLBACK");
        if (rb == NULL || rb[0] != '0')
        {
            return MATCH_ROLLBACK_DELAY;
        }
    }
    for (slot = 0; slot < NET_MAX_PLAYERS; slot++)
    {
        const NetMember *m = netSessionMemberInSlot(slot);
        s32 rtt;
        if (m == NULL || m->id == netSessionSelf())
        {
            continue;
        }
        rtt = m->rtt;
        if (m->link == NET_LINK_RELAYED && rtt < 100)
        {
            rtt = 100;   /* relayed, not measured yet (a quick start): assume a slow path */
        }
        if (rtt > rtt1)
        {
            rtt2 = rtt1;
            rtt1 = rtt;
        }
        else if (rtt > rtt2)
        {
            rtt2 = rtt;
        }
    }
    ms = (rtt1 + rtt2) * 3 / 4 + 20;
    if (ms < MATCH_INPUT_DELAY_MS)
    {
        ms = MATCH_INPUT_DELAY_MS;
    }
    else
    {
        netLog("slow links (round trips %d / %d ms): input delay %d ms", (int) rtt1, (int) rtt2, (int) ms);
    }
    d = (ms * MATCH_TICK_HZ + 999) / 1000;
    return (d < MATCH_INPUT_DELAY_MIN) ? MATCH_INPUT_DELAY_MIN : (d > MATCH_INPUT_DELAY_MAX) ? MATCH_INPUT_DELAY_MAX : d;
}

/* FEEL: how evenly this machine's own player turned and moved from one shown
 * tick to the next - a steady mouse or stick should give a steady step; a
 * correction that loses or repeats the player's own input shows up as a
 * step of 0 or a spike (logged with the 10 s line, "own turn / own step") */
static struct
{
    s32 have;
    f32 theta, x, z;
    s32 n, still;
    f32 turnMin, turnMax, turnSum, stepMin, stepMax, stepSum;
} sFeel;

static void feelReset(void)
{
    sFeel.n = 0;
    sFeel.still = 0;
    sFeel.turnMin = sFeel.stepMin = 1e9f;
    sFeel.turnMax = sFeel.stepMax = 0.0f;
    sFeel.turnSum = sFeel.stepSum = 0.0f;
}

static void feelTick(void)
{
    f32 theta, x, z, turn, step;

    if (!netGameLocalView(netSessionLocalSlot(), &theta, &x, &z))
    {
        sFeel.have = 0;
        return;
    }
    if (sFeel.have)
    {
        turn = theta - sFeel.theta;
        turn = (turn > 180.0f) ? turn - 360.0f : (turn < -180.0f) ? turn + 360.0f : turn;
        turn = (turn < 0.0f) ? -turn : turn;
        step = sqrtf((x - sFeel.x) * (x - sFeel.x) + (z - sFeel.z) * (z - sFeel.z));
        sFeel.n++;
        sFeel.turnSum += turn;
        sFeel.stepSum += step;
        sFeel.turnMin = (turn < sFeel.turnMin) ? turn : sFeel.turnMin;
        sFeel.turnMax = (turn > sFeel.turnMax) ? turn : sFeel.turnMax;
        sFeel.stepMin = (step < sFeel.stepMin) ? step : sFeel.stepMin;
        sFeel.stepMax = (step > sFeel.stepMax) ? step : sFeel.stepMax;
        if (turn == 0.0f && step == 0.0f)
        {
            sFeel.still++;
        }
    }
    sFeel.have = 1;
    sFeel.theta = theta;
    sFeel.x = x;
    sFeel.z = z;
}

static void onTick(s32 tick)
{
    extern s32 portRollbackResimulating(void);

    netDesyncOnTick(tick);
    if (!portRollbackResimulating())
    {
        feelTick();
    }
    if (tick > 0 && (tick % 600) == 0 && !portRollbackResimulating())
    {   /* every 10 s: the health of the match */
        const NetLockstepStats st = netLockstepStats();
        netLog("match tick %d | stalls %d | desyncs %d | dropped %d | guessed %d, rollbacks %d (%d ticks again, deepest %d) | ahead %.1f, skipped %d",
               (int) tick, (int) st.stalls, (int) netDesyncCount(), (int) st.dropped, (int) st.predicted,
               (int) st.rollbacks, (int) st.rolledTicks, (int) st.deepest, (double) st.ahead, (int) st.skipped);
        {
            char who[256];
            netGameDescribe(st.players, who, sizeof(who));
            netLog("  %s", who);
        }
        if (sFeel.n > 0)
        {
            netLog("  own turn %.2f / %.2f / %.2f deg, own step %.1f / %.1f / %.1f (min / mean / max per tick), %d of %d ticks still",
                   (double) sFeel.turnMin, (double) (sFeel.turnSum / sFeel.n), (double) sFeel.turnMax,
                   (double) sFeel.stepMin, (double) (sFeel.stepSum / sFeel.n), (double) sFeel.stepMax, (int) sFeel.still,
                   (int) sFeel.n);
            feelReset();
        }
    }
}

void netMatchHostStart(void)
{
    static u8 buf[NET_MATCH_START_MAX + 32];
    NetWriter w;
    s32 length;

    if (!netSessionIsHost())
    {
        return;
    }
    length = netGameCaptureMatch(s.start, sizeof(s.start));
    if (length <= 0)
    {
        netSessionSetStatus("could not pack the match settings");
        return;
    }
    s.matchId = (u32) osGetTime() ^ ((u32) netSessionSelf() << 24);
    s.seed = (u64) osGetTime() * 6364136223846793005ull + 1442695040888963407ull;
    s.startLength = length;
    s.inputDelay = inputDelay();

    netWriterInit(&w, buf, sizeof(buf));
    netWriteU8(&w, NET_MSG_MATCH_START);
    netWriteU32(&w, s.matchId);
    netWriteU64(&w, s.seed);
    netWriteU8(&w, (u8) s.inputDelay);
    netWriteU16(&w, (u16) length);
    netWriteBytes(&w, s.start, length);
    netCoreSend(0, NET_CH_RELIABLE, &w);
    netSessionSetStatus("starting the match");
}

void netMatchOnMessage(s32 fromPeer, NetReader *r)
{
    u32 matchId;
    u64 seed;
    s32 delay;
    s32 length;

    if (fromPeer != netSessionHostPeer())
    {
        return;
    }
    matchId = netReadU32(r);
    seed = netReadU64(r);
    delay = netReadU8(r);
    length = netReadU16(r);
    if (r->failed || length <= 0 || length > (s32) sizeof(s.start))
    {
        return;
    }
    netReadBytes(r, s.start, length);
    if (r->failed)
    {
        return;
    }
    s.matchId = matchId;
    s.seed = seed;
    s.inputDelay = (delay >= MATCH_INPUT_DELAY_MIN && delay <= MATCH_INPUT_DELAY_MAX) ? delay : inputDelay();
    s.startLength = length;
    netLog("the host started match %u", matchId);
}

s32 netMatchTakeStart(u8 *buf, s32 cap)
{
    const s32 n = s.startLength;

    if (n <= 0 || n > cap || netSessionState() != NET_SESSION_LOBBY)
    {
        return 0;
    }
    memcpy(buf, s.start, (size_t) n);
    s.startLength = 0;
    s.armed = 1;
    return n;
}

void netMatchStageBegin(s32 stage)
{
    NetLockstepConfig cfg;

    /* the menus are a stage too: only the stage the start chose begins the match */
    if (!s.armed || stage != netGameMatchStage())
    {
        return;
    }
    s.armed = 0;
    sFeel.have = 0;
    feelReset();

    memset(&cfg, 0, sizeof(cfg));
    cfg.matchId = s.matchId;
    cfg.players = netGameMatchPlayers();
    cfg.localSlot = netSessionLocalSlot();
    cfg.inputDelay = (s.inputDelay > 0) ? s.inputDelay : inputDelay(); /* the host's, for everyone */
    cfg.hooks.slotOfPeer = netSessionSlotOfPeer;
    cfg.hooks.peerInSlot = netSessionPeerInSlot;
    cfg.hooks.onTick = onTick;
    cfg.hooks.onFinal = netDesyncOnFinal;
    if (cfg.localSlot < 0 || cfg.localSlot >= cfg.players)
    {
        netSessionSetStatus("no player slot for this machine - match not started");
        return;
    }

    netGameSeed(s.seed);
    netLockstepBegin(&cfg);
    netDesyncBegin(s.matchId, cfg.players, cfg.localSlot);
    netGameActionsNetMode(1);
    netGameInstallPlayback(netLockstepPlayback, cfg.players);
    netLog("match %u on stage %d: %d players, you are P%d, input delay %d ticks (%d ms)",
           s.matchId, (int) stage, (int) cfg.players, (int) cfg.localSlot + 1, (int) cfg.inputDelay,
           (int) (cfg.inputDelay * 1000 / MATCH_TICK_HZ));
}

void netMatchStageEnd(void)
{
    NetLockstepStats st;

    /* not s.armed: leaving the menus to load the match unloads the menus' stage */
    if (!netLockstepActive())
    {
        return;
    }
    st = netLockstepStats();
    netGameRemovePlayback();
    netGameActionsNetMode(0);
    netDesyncEnd();
    netLockstepEnd();
    netLog("match %u over after %d ticks (%d stalls, %d desyncs)", s.matchId, (int) st.tick, (int) st.stalls,
           (int) netDesyncCount());
}

s32 netMatchActive(void)
{
    return netLockstepActive();
}

void netMatchRequestEnd(void)
{
    u8 buf[8];
    NetWriter w;

    if (!netLockstepActive())
    {
        return;
    }
    netWriterInit(&w, buf, sizeof(buf));
    netWriteU8(&w, NET_MSG_MATCH_END);
    netWriteU32(&w, s.matchId);
    netCoreSend(0, NET_CH_RELIABLE, &w);
    s.endPending = 1;
    netLog("leaving match %u: it ends for everyone", s.matchId);
}

void netMatchOnEnd(s32 fromPeer, NetReader *r)
{
    const u32 matchId = netReadU32(r);

    if (r->failed || matchId != s.matchId || !netLockstepActive())
    {
        return;   /* an old match's, or none running */
    }
    s.endPending = 1;
    netLog("peer %d left match %u: it ends", (int) fromPeer, matchId);
}

s32 netMatchTakeEnd(void)
{
    const s32 e = s.endPending;
    s.endPending = 0;
    return e;
}