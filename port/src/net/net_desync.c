/**
 * net_desync.c - fingerprint exchange (see net_desync.h).
 *
 * Message owned here (reliable): NET_MSG_STATE_HASH  u32 match, u32 tick, u32 hash
 */
#include <string.h>
#include "net_desync.h"
#include "net_core.h"
#include "net_game.h"
#include "net_message.h"
#include "net_session.h"

#define DS_SLOTS 16   /* fingerprints kept: 8 seconds' worth */

typedef struct HashSlot
{
    s32 tick;         /* -1 = empty */
    u32 hash;
} HashSlot;

static struct
{
    s32 active;
    u32 matchId;
    s32 players;
    s32 localSlot;
    HashSlot mine[DS_SLOTS];
    HashSlot theirs[NET_MAX_PLAYERS][DS_SLOTS];   /* arrived before ours */
    s32 desyncs;
} s;

static s32 slotIndex(s32 tick)
{
    return (tick / NET_DESYNC_EVERY) % DS_SLOTS;
}

static void compare(s32 playerSlot, s32 tick, u32 mine, u32 theirs)
{
    if (mine != theirs)
    {
        const NetMember *m = netSessionMemberInSlot(playerSlot);
        s.desyncs++;
        netSessionSetStatus("DESYNC with %s at tick %d", (m != NULL) ? m->name : "?", (int) tick);
        netLog("desync detail: tick %d mine %08x theirs %08x", (int) tick, mine, theirs);
    }
}

void netDesyncBegin(u32 matchId, s32 players, s32 localSlot)
{
    s32 p, k;

    memset(&s, 0, sizeof(s));
    s.matchId = matchId;
    s.players = players;
    s.localSlot = localSlot;
    for (k = 0; k < DS_SLOTS; k++)
    {
        s.mine[k].tick = -1;
        for (p = 0; p < NET_MAX_PLAYERS; p++)
        {
            s.theirs[p][k].tick = -1;
        }
    }
    s.active = 1;
}

void netDesyncEnd(void)
{
    s.active = 0;
}

s32 netDesyncCount(void)
{
    return s.desyncs;
}

void netDesyncOnTick(s32 tick)
{
    const s32 k = slotIndex(tick);
    u8 buf[16];
    NetWriter w;
    s32 p;

    if (!s.active || tick <= 0 || (tick % NET_DESYNC_EVERY) != 0)
    {
        return;
    }
    s.mine[k].tick = tick;
    s.mine[k].hash = netGameFingerprint(s.players);

    netWriterInit(&w, buf, sizeof(buf));
    netWriteU8(&w, NET_MSG_STATE_HASH);
    netWriteU32(&w, s.matchId);
    netWriteU32(&w, (u32) tick);
    netWriteU32(&w, s.mine[k].hash);
    netCoreSend(0, NET_CH_RELIABLE, &w);

    for (p = 0; p < s.players; p++)
    {
        if (p != s.localSlot && s.theirs[p][k].tick == tick)
        {
            compare(p, tick, s.mine[k].hash, s.theirs[p][k].hash);
        }
    }
}

void netDesyncOnMessage(s32 fromPeer, NetReader *r)
{
    const u32 match = netReadU32(r);
    const s32 tick = (s32) netReadU32(r);
    const u32 hash = netReadU32(r);
    const s32 slot = netSessionSlotOfPeer(fromPeer);
    const s32 k = slotIndex(tick);

    if (!s.active || r->failed || match != s.matchId || slot < 0 || slot >= s.players)
    {
        return;
    }
    if (s.mine[k].tick == tick)
    {
        compare(slot, tick, s.mine[k].hash, hash);
    }
    else
    {
        s.theirs[slot][k].tick = tick;
        s.theirs[slot][k].hash = hash;
    }
}
