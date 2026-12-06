/**
 * net_queue.h - the two queues every transport implementation needs: events
 * for the core to poll, and received messages for it to read. Fixed-size,
 * no allocation; a full queue drops the newest entry and says so.
 */
#ifndef NET_QUEUE_H
#define NET_QUEUE_H

#include <ultra64.h>
#include "net_transport.h"

#define NET_EVENT_QUEUE_LEN    32
#define NET_MESSAGE_QUEUE_LEN  64
#define NET_MESSAGE_MAX        4400   /* the largest message: a match start (net_match.h) */

typedef struct NetEventQueue
{
    NetEvent items[NET_EVENT_QUEUE_LEN];
    s32 head;
    s32 count;
} NetEventQueue;

typedef struct NetQueuedMessage
{
    s32 from;
    NetChannel ch;
    f64 deliverAtMs;      /* 0 = now (the loopback transport delays to simulate lag) */
    s32 len;
    u8 data[NET_MESSAGE_MAX];
} NetQueuedMessage;

typedef struct NetMessageQueue
{
    NetQueuedMessage items[NET_MESSAGE_QUEUE_LEN];
    s32 head;
    s32 count;
} NetMessageQueue;

void netEventQueueClear(NetEventQueue *q);
void netEventQueuePush(NetEventQueue *q, const NetEvent *e);
s32  netEventQueuePop(NetEventQueue *q, NetEvent *out);

/** An event of `type`, everything else zero; text is optional. */
NetEvent netEventMake(NetEventType type, s32 peer, const char *text);

void netMessageQueueClear(NetMessageQueue *q);
s32  netMessageQueuePush(NetMessageQueue *q, s32 from, NetChannel ch, const u8 *data, s32 len, f64 deliverAtMs);
/** The oldest message whose time has come (nowMs), or -1. */
s32  netMessageQueuePop(NetMessageQueue *q, f64 nowMs, s32 *from, NetChannel *ch, u8 *buf, s32 cap);

#endif /* NET_QUEUE_H */
