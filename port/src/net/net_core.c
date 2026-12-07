/**
 * net_core.c - transport ownership and message routing (see net_core.h).
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "net_core.h"
#include "net_queue.h"
#include "net_desync.h"
#include "net_lockstep.h"
#include "net_match.h"
#include "net_message.h"
#include "net_session.h"
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

extern void portConLogf(const char *fmt, ...);   /* port_console.c */
extern const char *portBuildString(void);         /* sysstubs.c */
extern OSTime osGetTime(void);

#define CORE_MAX_EVENTS_PER_TICK   64
#define CORE_MAX_MESSAGES_PER_TICK 256
#define CORE_MESSAGE_MAX           (8 * 1024)

static const NetTransport *sTransport;

static const NetTransport *platformDefault(void)
{
    const NetTransport *t = netTransportWeb();          /* the browser build */
    if (t == NULL)
    {
        t = netTransportLan();                          /* the desktop builds */
    }
    return (t != NULL) ? t : netTransportLoopback();
}

const NetTransport *netCoreTransport(void)
{
    if (sTransport == NULL)
    {
        sTransport = platformDefault();
    }
    return sTransport;
}

s32 netCoreUseTransport(const NetTransport *t)
{
    if (t == NULL || netSessionState() == NET_SESSION_LOBBY || netMatchActive())
    {
        return 0;
    }
    if (sTransport != NULL && sTransport != t)
    {
        sTransport->leave();
    }
    sTransport = t;
    netLog("transport: %s", t->name);
    return 1;
}

void netCoreSend(s32 peer, NetChannel ch, const NetWriter *w)
{
    if (w->failed || w->len <= 0)
    {
        netLog("dropped an oversized message (type %c)", (w->len > 0) ? (char) w->data[0] : '?');
        return;
    }
    netCoreTransport()->send(peer, ch, w->data, w->len);
}

static void dispatch(s32 from, const u8 *data, s32 len)
{
    NetReader r;
    u8 type;

    netReaderInit(&r, data, len);
    type = netReadU8(&r);
    switch (type)
    {
        case NET_MSG_LOBBY_STATE:
        case NET_MSG_READY:
        case NET_MSG_CHAT:
        case NET_MSG_SETTINGS:
        case NET_MSG_MEMBER_STATE:
        case NET_MSG_NAME:
            netSessionOnMessage(from, type, &r);
            break;
        case NET_MSG_MATCH_START:
            netMatchOnMessage(from, &r);
            break;
        case NET_MSG_MATCH_END:
            netMatchOnEnd(from, &r);
            break;
        case NET_MSG_FRAMES:
        case NET_MSG_FRAMES_RESEND:
        case NET_MSG_FRAMES_NACK:
            netLockstepOnMessage(from, type, &r);
            break;
        case NET_MSG_STATE_HASH:
            netDesyncOnMessage(from, &r);
            break;
        default:
            break;   /* unknown: a newer peer; ignore */
    }
}

/* GE_NETLAG=<ms>: testing. Every match message (input frames, resends,
 * fingerprints) is held that long after it arrives, so two copies on one
 * machine play as if far apart; lobby traffic goes through at once. */
static s32 netLagMs(void)
{
    static s32 ms = -1;
    if (ms < 0)
    {
        const char *e = getenv("GE_NETLAG");
        ms = (e != NULL && atoi(e) > 0) ? atoi(e) : 0;
        if (ms > 0)
        {
            netLog("GE_NETLAG: holding every match message %d ms (testing)", (int) ms);
        }
    }
    return ms;
}

static NetMessageQueue sLagged;

static s32 isMatchTraffic(u8 type)
{
    return type == NET_MSG_FRAMES || type == NET_MSG_FRAMES_RESEND || type == NET_MSG_FRAMES_NACK
        || type == NET_MSG_STATE_HASH;
}

void netCoreTick(void)
{
    static u8 message[CORE_MESSAGE_MAX];
    const NetTransport *t;
    NetEvent e;
    s32 guard;

    if (netSessionState() == NET_SESSION_OFF && !netMatchActive())
    {
        return;   /* never used this run: nothing to drain */
    }
    t = netCoreTransport();
    t->update();
    for (guard = 0; guard < CORE_MAX_EVENTS_PER_TICK && t->pollEvent(&e); guard++)
    {
        netSessionOnEvent(&e);
    }
    for (guard = 0; guard < CORE_MAX_MESSAGES_PER_TICK; guard++)
    {
        s32 from = 0;
        NetChannel ch = NET_CH_RELIABLE;
        const s32 n = t->recv(&from, &ch, message, sizeof(message));
        if (n < 0)
        {
            break;
        }
        if (n > 0)
        {
            if (netLagMs() > 0 && isMatchTraffic(message[0]))
            {
                netMessageQueuePush(&sLagged, from, ch, message, n, netCoreNowMs() + (f64) netLagMs());
            }
            else
            {
                dispatch(from, message, n);
            }
        }
    }
    for (guard = 0; guard < CORE_MAX_MESSAGES_PER_TICK; guard++)
    {
        s32 from = 0;
        NetChannel ch = NET_CH_RELIABLE;
        const s32 n = netMessageQueuePop(&sLagged, netCoreNowMs(), &from, &ch, message, sizeof(message));
        if (n <= 0)
        {
            break;
        }
        dispatch(from, message, n);
    }
}

f64 netCoreNowMs(void)
{
#ifdef __EMSCRIPTEN__
    return emscripten_get_now();
#else
    return (f64) osGetTime() / 46875.0;   /* libultra counts at 46.875 MHz */
#endif
}

const char *netCoreBuildId(void)
{
    static char id[64];
    char *p;

    if (id[0] == '\0')
    {
        snprintf(id, sizeof(id), "%s|%s %s", portBuildString(), __DATE__, __TIME__);
        for (p = id; *p != '\0'; p++)
        {
            if (*p == ' ')
            {
                *p = '_';
            }
        }
    }
    return id;
}

void netLog(const char *fmt, ...)
{
    char line[256];
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    portConLogf("ge: net: %s\n", line);
    fflush(stderr);   /* net events are rare and wanted at once (a redirected stderr buffers) */
}
