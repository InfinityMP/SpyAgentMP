/**
 * net_reliable.c - selective-repeat ARQ (see net_reliable.h).
 * Sequence numbers wrap; they are compared by signed difference.
 */
#include <string.h>
#include "net_reliable.h"

static s32 seqBefore(u32 a, u32 b)
{
    return (s32) (a - b) < 0;
}

static NetReliableSlot *slotFor(NetReliableSlot *ring, u32 seq)
{
    return &ring[seq % NET_RELIABLE_WINDOW];
}

void netReliableReset(NetReliable *r)
{
    s32 i;
    r->nextSeq = 0;
    r->nextExpected = 0;
    r->ackDue = 0;
    for (i = 0; i < NET_RELIABLE_WINDOW; i++)
    {
        r->out[i].used = 0;
        r->in[i].used = 0;
    }
}

s32 netReliableQueue(NetReliable *r, const u8 *data, s32 len)
{
    NetReliableSlot *slot = slotFor(r->out, r->nextSeq);

    if (len < 0 || len > NET_RELIABLE_MSG_MAX || slot->used)
    {
        return 0;   /* the oldest unacknowledged message still holds this slot */
    }
    slot->used = 1;
    slot->seq = r->nextSeq++;
    slot->lastSentMs = -1.0;
    slot->len = len;
    memcpy(slot->data, data, (size_t) len);
    return 1;
}

void netReliableFlush(NetReliable *r, f64 nowMs, NetReliableEmit emit, void *ctx)
{
    const u32 ack = netReliableAck(r);
    s32 i;

    /* oldest first, so a burst of resends arrives in order */
    for (i = 0; i < NET_RELIABLE_WINDOW; i++)
    {
        NetReliableSlot *slot = slotFor(r->out, r->nextSeq + (u32) i);
        if (slot->used && (slot->lastSentMs < 0.0 || nowMs - slot->lastSentMs >= NET_RELIABLE_RESEND_MS))
        {
            slot->lastSentMs = nowMs;
            emit(ctx, slot->seq, ack, slot->data, slot->len);
            r->ackDue = 0;   /* piggybacked */
        }
    }
}

void netReliableOnAck(NetReliable *r, u32 ack)
{
    s32 i;
    for (i = 0; i < NET_RELIABLE_WINDOW; i++)
    {
        NetReliableSlot *slot = &r->out[i];
        if (slot->used && seqBefore(slot->seq, ack))
        {
            slot->used = 0;
        }
    }
}

void netReliableOnData(NetReliable *r, u32 seq, const u8 *data, s32 len)
{
    NetReliableSlot *slot;

    r->ackDue = 1;   /* even for a duplicate: our previous ack may have been lost */
    if (seqBefore(seq, r->nextExpected) || !seqBefore(seq, r->nextExpected + NET_RELIABLE_WINDOW)
        || len < 0 || len > NET_RELIABLE_MSG_MAX)
    {
        return;
    }
    slot = slotFor(r->in, seq);
    if (!slot->used)
    {
        slot->used = 1;
        slot->seq = seq;
        slot->len = len;
        memcpy(slot->data, data, (size_t) len);
    }
}

s32 netReliablePop(NetReliable *r, u8 *buf, s32 cap)
{
    NetReliableSlot *slot = slotFor(r->in, r->nextExpected);
    s32 n;

    if (!slot->used || slot->seq != r->nextExpected)
    {
        return -1;
    }
    n = (slot->len < cap) ? slot->len : cap;
    memcpy(buf, slot->data, (size_t) n);
    slot->used = 0;
    r->nextExpected++;
    return n;
}

u32 netReliableAck(const NetReliable *r)
{
    return r->nextExpected;
}

s32 netReliableTakeAckDue(NetReliable *r)
{
    const s32 due = r->ackDue;
    r->ackDue = 0;
    return due;
}
