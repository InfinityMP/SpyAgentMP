/**
 * net_reliable.h - ordered, acknowledged delivery over one unreliable link.
 *
 * Selective-repeat ARQ with a fixed window: every message gets a sequence
 * number and is resent until the other side's cumulative ack passes it; the
 * receiver buffers early arrivals and releases messages strictly in order.
 * The channel knows nothing of sockets: the owner moves its packets (the
 * `emit` callback out, OnData / OnAck in), so it works over any datagram
 * link and can be tested in isolation.
 */
#ifndef NET_RELIABLE_H
#define NET_RELIABLE_H

#include <ultra64.h>

#define NET_RELIABLE_WINDOW    32
#define NET_RELIABLE_MSG_MAX   4400   /* fits a match start (net_match.h) plus headers */
#define NET_RELIABLE_RESEND_MS 100.0

typedef struct NetReliableSlot
{
    s32 used;
    u32 seq;
    f64 lastSentMs;   /* < 0: never sent */
    s32 len;
    u8 data[NET_RELIABLE_MSG_MAX];
} NetReliableSlot;

typedef struct NetReliable
{
    u32 nextSeq;                                  /* next sequence number to assign */
    u32 nextExpected;                             /* receiver: everything before it is delivered */
    s32 ackDue;                                   /* receiver: an ack should go out */
    NetReliableSlot out[NET_RELIABLE_WINDOW];     /* sent, not yet acknowledged */
    NetReliableSlot in[NET_RELIABLE_WINDOW];      /* received ahead of order */
} NetReliable;

/** Puts one data packet on the wire: (seq, ack to piggyback, payload). */
typedef void (*NetReliableEmit)(void *ctx, u32 seq, u32 ack, const u8 *data, s32 len);

void netReliableReset(NetReliable *r);

/** Accept a message for delivery: 0 when it is too big or the window is full. */
s32  netReliableQueue(NetReliable *r, const u8 *data, s32 len);

/** Send every queued message that is new or has waited NET_RELIABLE_RESEND_MS. */
void netReliableFlush(NetReliable *r, f64 nowMs, NetReliableEmit emit, void *ctx);

/** The other side has everything before `ack`. */
void netReliableOnAck(NetReliable *r, u32 ack);

/** A data packet arrived (duplicates and far-future packets are ignored). */
void netReliableOnData(NetReliable *r, u32 seq, const u8 *data, s32 len);

/** Next message in order: its length, or -1. */
s32  netReliablePop(NetReliable *r, u8 *buf, s32 cap);

/** The cumulative ack to send, and whether one is owed (clears the flag). */
u32  netReliableAck(const NetReliable *r);
s32  netReliableTakeAckDue(NetReliable *r);

#endif /* NET_RELIABLE_H */
