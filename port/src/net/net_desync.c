/**
 * net_desync.c - fingerprint exchange (see net_desync.h).
 *
 * Message owned here (reliable): NET_MSG_STATE_HASH  u32 match, u32 tick, u32 hash,
 *                                 u8 count, count x u32 part (net_game.c: what each covers)
 */
#include <stdio.h>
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
    s32 sent;         /* final and sent; until then a rollback may note it again */
    u32 hash;
    s32 nparts;
    u32 parts[NET_GAME_MAX_PARTS];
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

/* which parts differ, as "P1 view, P2 crosshair" */
static void describe(const HashSlot *a, const HashSlot *b, char *out, s32 cap)
{
    s32 i, len = 0;

    out[0] = '\0';
    for (i = 0; i < a->nparts && i < b->nparts; i++)
    {
        if (a->parts[i] != b->parts[i] && len < cap - 1)
        {
            len += snprintf(out + len, cap - len, "%s%s", (len > 0) ? ", " : "", netGamePartName(i));
        }
    }
}

static void compare(s32 playerSlot, s32 tick, const HashSlot *mine, const HashSlot *theirs)
{
    if (mine->hash != theirs->hash)
    {
        const NetMember *m = netSessionMemberInSlot(playerSlot);
        char what[160];

        s.desyncs++;
        describe(mine, theirs, what, sizeof(what));
        netSessionSetStatus("DESYNC with %s at tick %d", (m != NULL) ? m->name : "?", (int) tick);
        if (s.desyncs <= 5 || (s.desyncs % 20) == 0)
        {   /* the first ones say where it split; later ones only that it still is */
            netLog("desync detail: tick %d differs in: %s", (int) tick, (what[0] != '\0') ? what : "(unknown)");
        }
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

    if (!s.active || tick <= 0 || (tick % NET_DESYNC_EVERY) != 0)
    {
        return;
    }
    if (s.mine[k].tick == tick && s.mine[k].sent)
    {
        return;   /* final already: a re-run cannot change it */
    }
    s.mine[k].tick = tick;
    s.mine[k].sent = 0;
    s.mine[k].nparts = netGameFingerprintParts(s.players, s.mine[k].parts);
    s.mine[k].hash = netGameFingerprint(s.players);
}

/* send a noted fingerprint and compare it with any that came first */
static void sendMine(s32 k)
{
    const s32 tick = s.mine[k].tick;
    u8 buf[16 + 4 * NET_GAME_MAX_PARTS];
    NetWriter w;
    s32 p, i;

    s.mine[k].sent = 1;
    netWriterInit(&w, buf, sizeof(buf));
    netWriteU8(&w, NET_MSG_STATE_HASH);
    netWriteU32(&w, s.matchId);
    netWriteU32(&w, (u32) tick);
    netWriteU32(&w, s.mine[k].hash);
    netWriteU8(&w, (u8) s.mine[k].nparts);
    for (i = 0; i < s.mine[k].nparts; i++)
    {
        netWriteU32(&w, s.mine[k].parts[i]);
    }
    netCoreSend(0, NET_CH_RELIABLE, &w);

    for (p = 0; p < s.players; p++)
    {
        if (p != s.localSlot && s.theirs[p][k].tick == tick)
        {
            compare(p, tick, &s.mine[k], &s.theirs[p][k]);
        }
    }
}

void netDesyncOnFinal(s32 tick)
{
    s32 k;

    if (!s.active)
    {
        return;
    }
    for (k = 0; k < DS_SLOTS; k++)
    {
        if (s.mine[k].tick > 0 && !s.mine[k].sent && s.mine[k].tick <= tick)
        {
            sendMine(k);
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
    HashSlot in;
    s32 i;

    in.tick = tick;
    in.hash = hash;
    in.nparts = netReadU8(r);
    if (in.nparts > NET_GAME_MAX_PARTS)
    {
        in.nparts = 0;
    }
    for (i = 0; i < in.nparts; i++)
    {
        in.parts[i] = netReadU32(r);
    }
    if (!s.active || r->failed || match != s.matchId || slot < 0 || slot >= s.players)
    {
        return;
    }
    if (s.mine[k].tick == tick && s.mine[k].sent)
    {
        compare(slot, tick, &s.mine[k], &in);
    }
    else
    {
        s.theirs[slot][k] = in;
    }
}
