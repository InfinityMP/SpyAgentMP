/**
 * net_queue.c - transport-side event and message queues (see net_queue.h).
 */
#include <stdio.h>
#include <string.h>
#include "net_queue.h"
#include "net_core.h"

void netEventQueueClear(NetEventQueue *q)
{
    q->head = 0;
    q->count = 0;
}

void netEventQueuePush(NetEventQueue *q, const NetEvent *e)
{
    if (q->count >= NET_EVENT_QUEUE_LEN)
    {
        netLog("event queue full - dropped event %d", (int) e->type);
        return;
    }
    q->items[(q->head + q->count) % NET_EVENT_QUEUE_LEN] = *e;
    q->count++;
}

s32 netEventQueuePop(NetEventQueue *q, NetEvent *out)
{
    if (q->count == 0)
    {
        return 0;
    }
    *out = q->items[q->head];
    q->head = (q->head + 1) % NET_EVENT_QUEUE_LEN;
    q->count--;
    return 1;
}

NetEvent netEventMake(NetEventType type, s32 peer, const char *text)
{
    NetEvent e;
    memset(&e, 0, sizeof(e));
    e.type = type;
    e.peer = peer;
    if (text != NULL)
    {
        snprintf(e.text, sizeof(e.text), "%s", text);
    }
    return e;
}

void netMessageQueueClear(NetMessageQueue *q)
{
    q->head = 0;
    q->count = 0;
}

s32 netMessageQueuePush(NetMessageQueue *q, s32 from, NetChannel ch, const u8 *data, s32 len, f64 deliverAtMs)
{
    NetQueuedMessage *m;

    if (len < 0 || len > NET_MESSAGE_MAX)
    {
        return 0;
    }
    if (q->count >= NET_MESSAGE_QUEUE_LEN)
    {
        netLog("message queue full - dropped a message");
        return 0;
    }
    m = &q->items[(q->head + q->count) % NET_MESSAGE_QUEUE_LEN];
    m->from = from;
    m->ch = ch;
    m->deliverAtMs = deliverAtMs;
    m->len = len;
    memcpy(m->data, data, (size_t) len);
    q->count++;
    return 1;
}

s32 netMessageQueuePop(NetMessageQueue *q, f64 nowMs, s32 *from, NetChannel *ch, u8 *buf, s32 cap)
{
    const NetQueuedMessage *m;
    s32 n;

    if (q->count == 0)
    {
        return -1;
    }
    m = &q->items[q->head];
    if (m->deliverAtMs > nowMs)
    {
        return -1;   /* in order: nothing behind it is due either */
    }
    n = (m->len < cap) ? m->len : cap;
    memcpy(buf, m->data, (size_t) n);
    *from = m->from;
    *ch = m->ch;
    q->head = (q->head + 1) % NET_MESSAGE_QUEUE_LEN;
    q->count--;
    return n;
}
