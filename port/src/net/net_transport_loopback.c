/**
 * net_transport_loopback.c - a lobby with a simulated second player.
 *
 * For testing the whole match path on one machine ("net loop"): hosting
 * creates a lobby that a simulated player joins at once. That player speaks
 * the real protocol, so no other module has a test branch:
 *   - it is READY as soon as it joins;
 *   - for every input-frame packet it receives it sends the same ticks back
 *     as neutral frames (it stands still);
 *   - it answers resend requests, and echoes state fingerprints (it trivially
 *     agrees, so a desync can only come from this machine).
 * netLoopbackSetLag delays its messages, to exercise the lockstep's waiting.
 */
#include <string.h>
#include "net_transport.h"
#include "net_codec.h"
#include "net_core.h"
#include "net_frame.h"
#include "net_message.h"
#include "net_queue.h"

#define LOOP_SELF  1
#define LOOP_PEER  2

static struct
{
    s32 inLobby;
    s32 lagMs;
    NetEventQueue events;
    NetMessageQueue inbox;
} s;

void netLoopbackSetLag(s32 ms)
{
    s.lagMs = (ms > 0) ? ms : 0;
}

/* a message from the simulated player, after the configured lag */
static void deliverFromPeer(NetChannel ch, const NetWriter *w)
{
    if (!w->failed)
    {
        netMessageQueuePush(&s.inbox, LOOP_PEER, ch, w->data, w->len, netCoreNowMs() + (f64) s.lagMs);
    }
}

static void peerSendsReady(void)
{
    u8 buf[4];
    NetWriter w;
    netWriterInit(&w, buf, sizeof(buf));
    netWriteU8(&w, NET_MSG_READY);
    netWriteU8(&w, 1);
    deliverFromPeer(NET_CH_RELIABLE, &w);
}

/* the same ticks, as the simulated player's neutral frames */
static void peerAnswersFrames(u8 replyType, u32 matchId, s32 first, s32 count)
{
    static u8 buf[16 + 64 * NET_FRAME_WIRE_BYTES];
    NetWriter w;
    NetFrame neutral;
    s32 k;

    netFrameNeutral(&neutral);
    netWriterInit(&w, buf, sizeof(buf));
    netWriteU8(&w, replyType);
    netWriteU32(&w, matchId);
    netWriteU32(&w, (u32) first);
    netWriteU8(&w, (u8) count);
    for (k = 0; k < count; k++)
    {
        netFrameWrite(&w, &neutral);
    }
    deliverFromPeer((replyType == NET_MSG_FRAMES) ? NET_CH_UNRELIABLE : NET_CH_RELIABLE, &w);
}

/* what the simulated player does with what this machine sends it */
static void peerReceives(const u8 *data, s32 len)
{
    NetReader r;
    const u8 *copy = data;
    u8 type;

    netReaderInit(&r, data, len);
    type = netReadU8(&r);
    switch (type)
    {
        case NET_MSG_FRAMES:
        {
            const u32 match = netReadU32(&r);
            const s32 first = (s32) netReadU32(&r);
            const s32 count = netReadU8(&r);
            if (!r.failed)
            {
                peerAnswersFrames(NET_MSG_FRAMES, match, first, count);
            }
            break;
        }
        case NET_MSG_FRAMES_NACK:
        {
            const u32 match = netReadU32(&r);
            const s32 tick = (s32) netReadU32(&r);
            if (!r.failed)
            {
                peerAnswersFrames(NET_MSG_FRAMES_RESEND, match, tick, 1);
            }
            break;
        }
        case NET_MSG_STATE_HASH:
        {
            NetWriter w;
            u8 buf[NET_MESSAGE_MAX];
            netWriterInit(&w, buf, sizeof(buf));
            netWriteBytes(&w, copy, len);   /* the same fingerprint: it agrees */
            deliverFromPeer(NET_CH_RELIABLE, &w);
            break;
        }
        default:
            break;   /* lobby state, chat, match start: nothing to answer */
    }
}

/* ---- NetTransport ------------------------------------------------------------------ */

static void loopOpen(const char *build, const char *playerName)
{
    NetEvent e = netEventMake(NET_EV_READY, 0, NULL);
    (void) build;
    (void) playerName;
    netEventQueuePush(&s.events, &e);
}

static void loopHost(const char *lobbyName, s32 maxPlayers)
{
    NetEvent e;
    (void) maxPlayers;

    netEventQueueClear(&s.events);
    netMessageQueueClear(&s.inbox);
    s.inLobby = 1;

    e = netEventMake(NET_EV_JOINED, 0, lobbyName);
    e.self = LOOP_SELF;
    e.host = LOOP_SELF;
    strcpy(e.lobbyId, "LOOPBACK");
    netEventQueuePush(&s.events, &e);

    e = netEventMake(NET_EV_PEER_JOINED, LOOP_PEER, "Simulated");
    netEventQueuePush(&s.events, &e);
    e = netEventMake(NET_EV_LINK, LOOP_PEER, NULL);
    e.value = NET_LINK_DIRECT;
    netEventQueuePush(&s.events, &e);
    peerSendsReady();
}

static void loopJoin(const char *lobbyId)
{
    NetEvent e = netEventMake(NET_EV_ERROR, 0, "the loopback transport can only host");
    (void) lobbyId;
    netEventQueuePush(&s.events, &e);
}

static void loopList(void)
{
    NetEvent e = netEventMake(NET_EV_LOBBY_LIST, 0, NULL);
    e.lobbyCount = 0;
    netEventQueuePush(&s.events, &e);
}

static void loopLeave(void)
{
    s.inLobby = 0;
    netMessageQueueClear(&s.inbox);
}

static void loopAdvertise(s32 players, s32 maxPlayers)
{
    (void) players;
    (void) maxPlayers;
}

static void loopUpdate(void)
{
}

static s32 loopPollEvent(NetEvent *out)
{
    return netEventQueuePop(&s.events, out);
}

static void loopSend(s32 peer, NetChannel ch, const u8 *data, s32 len)
{
    (void) ch;
    if (s.inLobby && (peer == 0 || peer == LOOP_PEER))
    {
        peerReceives(data, len);
    }
}

static s32 loopRecv(s32 *fromPeer, NetChannel *ch, u8 *buf, s32 cap)
{
    return netMessageQueuePop(&s.inbox, netCoreNowMs(), fromPeer, ch, buf, cap);
}

static const NetTransport sLoopback = {
    "loopback",
    loopOpen, loopHost, loopJoin, loopList, loopLeave, loopAdvertise,
    loopUpdate, loopPollEvent, loopSend, loopRecv
};

const NetTransport *netTransportLoopback(void)
{
    return &sLoopback;
}
