/**
 * net_transport_lan.c - the desktop transport: UDP on the local network,
 * built into the game binary (no server).
 *
 * Topology: a star. The host binds a well-known port and is the hub; each
 * guest has one link, to the host, and the host relays between guests (so a
 * guest sees the host as a direct link and other guests as relayed). Each
 * link carries a reliable channel (net_reliable.c) and plain datagrams.
 *
 * Datagram: u32 LAN_MAGIC, u8 kind, then by kind:
 *   DISCOVER  string build                       guest -> broadcast  "who hosts?"
 *   ADVERT    u32 key, string lobby, string host, u8 players, u8 max   host -> guest
 *             (key: picked per hosted lobby, so one heard on two addresses is one)
 *   HELLO     u32 nonce, string build, string name               guest -> host
 *   WELCOME   u32 nonce, u32 you, u32 host, string lobby         host -> guest
 *   REFUSE    u32 nonce, string why                              host -> guest
 *   RELIABLE  u32 seq, u32 ack, envelope
 *   ACK       u32 ack
 *   DATAGRAM  envelope                            (the unreliable channel)
 *   PING / PONG  u32 stamp (ms)                   keepalive and round trip
 *   BYE                                           leaving
 * Envelope: u8 what, u32 src, u32 dst (0 = everyone), then
 *   APP: the game's message | PEER: u8 present, string name (src = the peer)
 *   GONE: (src = the peer that left)
 */
#include "net_transport.h"

#ifndef __EMSCRIPTEN__

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "net_beholder.h"
#include "net_codec.h"
#include "net_core.h"
#include "net_queue.h"
#include "net_reliable.h"
#include "net_socket.h"

#define LAN_MAGIC          0x314C4547u   /* "GEL1" */
#define LAN_PORT_FIRST     27077
#define LAN_PORT_COUNT     4             /* hosts on one machine take the next free port */
#define LAN_MAX_LINKS      3             /* a host and up to three guests */
#define LAN_DATAGRAM_MAX   (NET_RELIABLE_MSG_MAX + 64)
#define LAN_HOST_ID        1

#define LAN_HELLO_EVERY_MS 400.0
#define LAN_JOIN_GIVE_UP_MS 5000.0
#define LAN_LIST_WAIT_MS   600.0
#define LAN_PING_EVERY_MS  1000.0
#define LAN_TIMEOUT_MS     6000.0
#define LAN_BH_JOIN_GIVE_UP_MS 45000.0   /* Beholder: STUN + up to 30 s of punching, then the relay */
#define LAN_BH_LIST_WAIT_MS    5000.0    /* how long a search waits for Beholder's room list */

enum LanKind
{
    LAN_DISCOVER = 1, LAN_ADVERT, LAN_HELLO, LAN_WELCOME, LAN_REFUSE,
    LAN_RELIABLE, LAN_ACK, LAN_DATAGRAM, LAN_PING, LAN_PONG, LAN_BYE
};

enum LanEnvelope
{
    LAN_ENV_APP = 0,
    LAN_ENV_PEER,
    LAN_ENV_GONE
};

typedef enum LanRole
{
    LAN_ROLE_NONE = 0,
    LAN_ROLE_HOST,
    LAN_ROLE_JOINING,
    LAN_ROLE_GUEST
} LanRole;

/* one UDP conversation: a guest (on the host) or the host (on a guest) */
typedef struct LanLink
{
    s32 used;
    s32 peer;                         /* the id at the other end */
    char name[NET_NAME_MAX + 1];
    NetAddress addr;
    u32 nonce;                        /* the HELLO it answered (host side) */
    f64 lastHeardMs;
    f64 lastPingMs;
    s32 windowFullLogged;             /* the "window full" warning was logged this stall */
    s32 relayed;                      /* through Beholder's relay, not peer to peer */
    NetReliable rel;
} LanLink;

static struct
{
    LanRole role;
    NetSocket sock;
    char build[64];
    char name[NET_NAME_MAX + 1];
    char lobbyName[NET_LOBBY_NAME_MAX + 1];
    s32 self;
    s32 nextPeerId;
    s32 maxPlayers;
    LanLink links[LAN_MAX_LINKS];

    /* joining */
    NetAddress joinAddr;
    u32 joinNonce;
    f64 joinStartMs, lastHelloMs;
    s32 bhWaiting;                          /* online room: Beholder is finding the host's address */
    s32 bhJoinRelayed;                      /* ... and it answered through its relay */
    NetAddress bhRelayFrom[LAN_MAX_LINKS];  /* host: joiners Beholder announced as relayed */
    s32 bhRelayNext;

    /* listing */
    s32 listing;
    f64 listUntilMs;
    s32 bhListing;                          /* Beholder's room list not in yet */
    f64 bhListUntilMs;
    NetLobbyEntry found[NET_LOBBY_LIST_MAX];
    u32 foundKey[NET_LOBBY_LIST_MAX];       /* the advertising lobby's key */
    s32 foundLoopback[NET_LOBBY_LIST_MAX];  /* heard only on 127.0.0.1 so far */
    s32 foundCount;
    u32 lobbyKey;                           /* host: identifies this lobby in adverts */

    NetEventQueue events;
    NetMessageQueue inbox;
} s;

/* ---- helpers ---------------------------------------------------------------------- */

static void pushEvent(NetEventType type, s32 peer, const char *text, s32 value)
{
    NetEvent e = netEventMake(type, peer, text);
    e.value = value;
    netEventQueuePush(&s.events, &e);
}

static void beginPacket(NetWriter *w, u8 *buf, s32 cap, u8 kind)
{
    netWriterInit(w, buf, cap);
    netWriteU32(w, LAN_MAGIC);
    netWriteU8(w, kind);
}

static void sendPacket(const NetAddress *to, const NetWriter *w)
{
    if (!w->failed)
    {
        netSocketSendTo(&s.sock, to, w->data, w->len);
    }
}

static void sendBare(const NetAddress *to, u8 kind)
{
    u8 buf[8];
    NetWriter w;
    beginPacket(&w, buf, sizeof(buf), kind);
    sendPacket(to, &w);
}

static LanLink *linkByAddr(const NetAddress *a)
{
    s32 i;
    for (i = 0; i < LAN_MAX_LINKS; i++)
    {
        if (s.links[i].used && netAddressEqual(&s.links[i].addr, a))
        {
            return &s.links[i];
        }
    }
    return NULL;
}

static LanLink *linkByPeer(s32 peer)
{
    s32 i;
    for (i = 0; i < LAN_MAX_LINKS; i++)
    {
        if (s.links[i].used && s.links[i].peer == peer)
        {
            return &s.links[i];
        }
    }
    return NULL;
}

static s32 linkCount(void)
{
    s32 i, n = 0;
    for (i = 0; i < LAN_MAX_LINKS; i++)
    {
        n += s.links[i].used;
    }
    return n;
}

static LanLink *addLink(s32 peer, const char *name, const NetAddress *addr)
{
    s32 i;
    for (i = 0; i < LAN_MAX_LINKS; i++)
    {
        LanLink *l = &s.links[i];
        if (!l->used)
        {
            memset(l, 0, sizeof(*l));
            l->used = 1;
            l->peer = peer;
            snprintf(l->name, sizeof(l->name), "%s", name);
            l->addr = *addr;
            l->lastHeardMs = netCoreNowMs();
            l->lastPingMs = l->lastHeardMs;
            netReliableReset(&l->rel);
            return l;
        }
    }
    return NULL;
}

/* ---- the two channels of a link -------------------------------------------------------- */

static void emitReliable(void *ctx, u32 seq, u32 ack, const u8 *data, s32 len)
{
    const LanLink *l = (const LanLink *) ctx;
    static u8 buf[LAN_DATAGRAM_MAX];
    NetWriter w;

    beginPacket(&w, buf, sizeof(buf), LAN_RELIABLE);
    netWriteU32(&w, seq);
    netWriteU32(&w, ack);
    netWriteBytes(&w, data, len);
    sendPacket(&l->addr, &w);
}

static void sendEnvelope(LanLink *l, NetChannel ch, u8 what, s32 src, s32 dst, const u8 *data, s32 len)
{
    static u8 env[NET_RELIABLE_MSG_MAX];
    NetWriter w;

    netWriterInit(&w, env, sizeof(env));
    netWriteU8(&w, what);
    netWriteU32(&w, (u32) src);
    netWriteU32(&w, (u32) dst);
    netWriteBytes(&w, data, len);
    if (w.failed)
    {
        netLog("lan: message too large (%d bytes)", (int) len);
        return;
    }
    if (ch == NET_CH_RELIABLE)
    {
        if (!netReliableQueue(&l->rel, w.data, w.len))
        {
            if (!l->windowFullLogged)
            {   /* once per stall: it repeats for every message until the
                 * peer answers again or times out */
                l->windowFullLogged = 1;
                netLog("lan: reliable window to %s is full - messages are being lost", l->name);
            }
            return;
        }
        l->windowFullLogged = 0;
        netReliableFlush(&l->rel, netCoreNowMs(), emitReliable, l);
    }
    else
    {
        static u8 buf[LAN_DATAGRAM_MAX];
        NetWriter p;
        beginPacket(&p, buf, sizeof(buf), LAN_DATAGRAM);
        netWriteBytes(&p, w.data, w.len);
        sendPacket(&l->addr, &p);
    }
}

/* host: tell `to` that `about` is in the lobby */
static void sendPeerNotice(LanLink *to, s32 about, const char *name, s32 present)
{
    u8 buf[NET_NAME_MAX + 4];
    NetWriter w;
    netWriterInit(&w, buf, sizeof(buf));
    netWriteU8(&w, (u8) present);
    netWriteString(&w, name);
    sendEnvelope(to, NET_CH_RELIABLE, LAN_ENV_PEER, about, to->peer, w.data, w.len);
}

/* ---- lifecycle -------------------------------------------------------------------------- */

static void resetSession(void)
{
    if (s.role == LAN_ROLE_HOST)
    {
        netBhHostStop();
    }
    if (s.bhWaiting)
    {
        netBhCancelJoin();
        s.bhWaiting = 0;
    }
    memset(s.links, 0, sizeof(s.links));
    netMessageQueueClear(&s.inbox);
    s.role = LAN_ROLE_NONE;
    s.self = 0;
    s.listing = 0;
    s.bhListing = 0;
}

static void closeSession(const char *why)
{
    const LanRole was = s.role;
    s32 i;

    for (i = 0; i < LAN_MAX_LINKS; i++)
    {
        if (s.links[i].used)
        {
            sendBare(&s.links[i].addr, LAN_BYE);
        }
    }
    resetSession();
    netSocketClose(&s.sock);
    if (why != NULL && (was == LAN_ROLE_GUEST || was == LAN_ROLE_HOST))
    {
        pushEvent(NET_EV_CLOSED, 0, why, 0);
    }
}

static s32 openSocket(u16 port)
{
    netSocketClose(&s.sock);
    return netSocketOpen(&s.sock, port);
}

/* host: the first free port of the LAN range */
static s32 openHostSocket(void)
{
    s32 i;
    for (i = 0; i < LAN_PORT_COUNT; i++)
    {
        if (openSocket((u16) (LAN_PORT_FIRST + i)))
        {
            return 1;
        }
    }
    return 0;
}

/* ---- host side --------------------------------------------------------------------------- */

static void hostOnDiscover(const NetAddress *from, NetReader *r)
{
    char build[64];
    u8 buf[128];
    NetWriter w;

    netReadString(r, build, sizeof(build));
    if (r->failed || strcmp(build, s.build) != 0)
    {
        return;   /* a different game build cannot play with us: stay invisible */
    }
    beginPacket(&w, buf, sizeof(buf), LAN_ADVERT);
    netWriteU32(&w, s.lobbyKey);
    netWriteString(&w, s.lobbyName);
    netWriteString(&w, s.name);
    netWriteU8(&w, (u8) (linkCount() + 1));
    netWriteU8(&w, (u8) s.maxPlayers);
    sendPacket(from, &w);
}

static void hostRefuse(const NetAddress *to, u32 nonce, const char *why)
{
    u8 buf[128];
    NetWriter w;
    beginPacket(&w, buf, sizeof(buf), LAN_REFUSE);
    netWriteU32(&w, nonce);
    netWriteString(&w, why);
    sendPacket(to, &w);
}

static void hostWelcome(const LanLink *l)
{
    u8 buf[96];
    NetWriter w;
    beginPacket(&w, buf, sizeof(buf), LAN_WELCOME);
    netWriteU32(&w, l->nonce);
    netWriteU32(&w, (u32) l->peer);
    netWriteU32(&w, LAN_HOST_ID);
    netWriteString(&w, s.lobbyName);
    sendPacket(&l->addr, &w);
}

static void hostOnHello(const NetAddress *from, NetReader *r)
{
    const u32 nonce = netReadU32(r);
    char build[64], name[NET_NAME_MAX + 1];
    LanLink *l;
    s32 i;

    netReadString(r, build, sizeof(build));
    netReadString(r, name, sizeof(name));
    if (r->failed)
    {
        return;
    }
    l = linkByAddr(from);
    if (l != NULL)
    {
        if (l->nonce == nonce)
        {
            hostWelcome(l);   /* our WELCOME was lost: say it again */
        }
        return;
    }
    if (strcmp(build, s.build) != 0)
    {
        hostRefuse(from, nonce, "a different game version hosts this lobby");
        return;
    }
    if (linkCount() + 1 >= s.maxPlayers)
    {
        hostRefuse(from, nonce, "the lobby is full");
        return;
    }
    l = addLink(s.nextPeerId++, name, from);
    if (l == NULL)
    {
        hostRefuse(from, nonce, "the lobby is full");
        return;
    }
    l->nonce = nonce;
    for (i = 0; i < LAN_MAX_LINKS; i++)
    {
        if (netAddressEqual(&s.bhRelayFrom[i], from))
        {
            l->relayed = 1;
        }
    }
    hostWelcome(l);

    /* the newcomer learns who is here; everyone else learns of the newcomer */
    sendPeerNotice(l, LAN_HOST_ID, s.name, 1);
    for (i = 0; i < LAN_MAX_LINKS; i++)
    {
        LanLink *other = &s.links[i];
        if (other->used && other != l)
        {
            sendPeerNotice(l, other->peer, other->name, 1);
            sendPeerNotice(other, l->peer, l->name, 0);
        }
    }
    pushEvent(NET_EV_PEER_JOINED, l->peer, l->name, 0);
    pushEvent(NET_EV_LINK, l->peer, NULL, l->relayed ? NET_LINK_RELAYED : NET_LINK_DIRECT);
}

static void hostDropLink(LanLink *l, const char *why)
{
    const s32 peer = l->peer;
    s32 i;

    netLog("lan: %s left (%s)", l->name, why);
    l->used = 0;
    for (i = 0; i < LAN_MAX_LINKS; i++)
    {
        if (s.links[i].used)
        {
            sendEnvelope(&s.links[i], NET_CH_RELIABLE, LAN_ENV_GONE, peer, s.links[i].peer, NULL, 0);
        }
    }
    pushEvent(NET_EV_PEER_LEFT, peer, NULL, 0);
}

/* a game message from guest `l`: deliver here and/or pass it on */
static void hostRoute(LanLink *l, NetChannel ch, s32 dst, const u8 *data, s32 len)
{
    s32 i;

    if (dst == 0 || dst == LAN_HOST_ID)
    {
        netMessageQueuePush(&s.inbox, l->peer, ch, data, len, 0.0);
    }
    for (i = 0; i < LAN_MAX_LINKS; i++)
    {
        LanLink *other = &s.links[i];
        if (other->used && other != l && (dst == 0 || dst == other->peer))
        {
            sendEnvelope(other, ch, LAN_ENV_APP, l->peer, dst, data, len);
        }
    }
}

/* ---- guest side -------------------------------------------------------------------------- */

static void guestSendHello(void)
{
    u8 buf[128];
    NetWriter w;

    beginPacket(&w, buf, sizeof(buf), LAN_HELLO);
    netWriteU32(&w, s.joinNonce);
    netWriteString(&w, s.build);
    netWriteString(&w, s.name);
    sendPacket(&s.joinAddr, &w);
    s.lastHelloMs = netCoreNowMs();
}

static void guestOnWelcome(const NetAddress *from, NetReader *r)
{
    const u32 nonce = netReadU32(r);
    const s32 you = (s32) netReadU32(r);
    const s32 host = (s32) netReadU32(r);
    char lobby[NET_LOBBY_NAME_MAX + 1];
    NetEvent e;

    netReadString(r, lobby, sizeof(lobby));
    if (r->failed || s.role != LAN_ROLE_JOINING || nonce != s.joinNonce || !netAddressEqual(from, &s.joinAddr))
    {
        return;
    }
    s.role = LAN_ROLE_GUEST;
    s.self = you;
    {
        LanLink *l = addLink(host, "host", from);
        if (l != NULL)
        {
            l->relayed = s.bhJoinRelayed;
        }
    }

    e = netEventMake(NET_EV_JOINED, 0, lobby);
    e.self = you;
    e.host = host;
    netAddressFormat(from, e.lobbyId, sizeof(e.lobbyId));
    netEventQueuePush(&s.events, &e);
}

static void guestOnRefuse(NetReader *r)
{
    const u32 nonce = netReadU32(r);
    char why[NET_EVENT_TEXT_MAX];

    netReadString(r, why, sizeof(why));
    if (!r->failed && s.role == LAN_ROLE_JOINING && nonce == s.joinNonce)
    {
        resetSession();
        pushEvent(NET_EV_ERROR, 0, why, 0);
    }
}

static s32 isOnline(const NetLobbyEntry *e)
{
    return strncmp(e->id, NET_BH_ID_PREFIX, sizeof(NET_BH_ID_PREFIX) - 1) == 0;
}

/* A LAN room and an online one are the same room when one of each has the
 * same name and size - for hosts on builds that put no LAN key in the
 * room's Beholder meta (net_beholder.c); the key decides when there is one */
static s32 sameRoom(const NetLobbyEntry *a, const NetLobbyEntry *b)
{
    return isOnline(a) != isOnline(b) && a->max == b->max && strcmp(a->name, b->name) == 0;
}

/* One lobby answers every probe that reaches it - the broadcast and the
 * loopback one when it runs on this machine - from a different address each
 * time, so lobbies are told apart by the key the host picked, not by address.
 * Of two addresses for one lobby the one other machines can reach is kept. */
static void guestOnAdvert(const NetAddress *from, NetReader *r)
{
    const NetAddress loopback = netAddressLoopback(from->port);
    NetLobbyEntry e;
    u32 key;
    s32 i;

    memset(&e, 0, sizeof(e));
    key = netReadU32(r);
    netReadString(r, e.name, sizeof(e.name));
    netReadString(r, e.host, sizeof(e.host));
    e.players = netReadU8(r);
    e.max = netReadU8(r);
    netAddressFormat(from, e.id, sizeof(e.id));
    if (r->failed || !s.listing)
    {
        return;
    }
    for (i = 0; i < s.foundCount; i++)
    {
        if (s.foundKey[i] == key || (s.foundKey[i] == 0 && sameRoom(&e, &s.found[i])))
        {
            if (isOnline(&s.found[i]))
            {   /* listed online first: on LAN it is reached directly */
                s.foundKey[i] = key;
                s.found[i] = e;
                s.foundLoopback[i] = netAddressEqual(from, &loopback);
            }
            else if (s.foundLoopback[i] && !netAddressEqual(from, &loopback))
            {
                s.found[i] = e;
                s.foundLoopback[i] = 0;
            }
            return;
        }
    }
    if (s.foundCount < NET_LOBBY_LIST_MAX)
    {
        s.foundKey[s.foundCount] = key;
        s.foundLoopback[s.foundCount] = netAddressEqual(from, &loopback);
        s.found[s.foundCount++] = e;
    }
}

/* ---- envelopes (both sides) -------------------------------------------------------------- */

static void onEnvelope(LanLink *l, NetChannel ch, const u8 *data, s32 len)
{
    NetReader r;
    u8 what;
    s32 src, dst;

    netReaderInit(&r, data, len);
    what = netReadU8(&r);
    src = (s32) netReadU32(&r);
    dst = (s32) netReadU32(&r);
    if (r.failed)
    {
        return;
    }

    if (s.role == LAN_ROLE_HOST)
    {
        /* guests may only speak for themselves, and only send game messages */
        if (what == LAN_ENV_APP && src == l->peer)
        {
            hostRoute(l, ch, dst, r.data + r.pos, netReaderRemaining(&r));
        }
        return;
    }

    switch (what)
    {
        case LAN_ENV_APP:
            netMessageQueuePush(&s.inbox, src, ch, r.data + r.pos, netReaderRemaining(&r), 0.0);
            break;
        case LAN_ENV_PEER:
        {
            const s32 present = netReadU8(&r);
            char name[NET_NAME_MAX + 1];
            netReadString(&r, name, sizeof(name));
            if (!r.failed)
            {
                if (src == l->peer)
                {
                    snprintf(l->name, sizeof(l->name), "%s", name);
                }
                pushEvent(present ? NET_EV_PEER_PRESENT : NET_EV_PEER_JOINED, src, name, 0);
                pushEvent(NET_EV_LINK, src, NULL, (src == l->peer && !l->relayed) ? NET_LINK_DIRECT : NET_LINK_RELAYED);
            }
            break;
        }
        case LAN_ENV_GONE:
            pushEvent(NET_EV_PEER_LEFT, src, NULL, 0);
            break;
        default:
            break;
    }
}

/* ---- packets ---------------------------------------------------------------------------------- */

static void onLinkPacket(LanLink *l, u8 kind, NetReader *r)
{
    const f64 now = netCoreNowMs();

    l->lastHeardMs = now;
    switch (kind)
    {
        case LAN_RELIABLE:
        {
            static u8 msg[NET_RELIABLE_MSG_MAX];
            const u32 seq = netReadU32(r);
            const u32 ack = netReadU32(r);
            s32 n;
            if (r->failed)
            {
                return;
            }
            netReliableOnAck(&l->rel, ack);
            netReliableOnData(&l->rel, seq, r->data + r->pos, netReaderRemaining(r));
            while ((n = netReliablePop(&l->rel, msg, sizeof(msg))) >= 0)
            {
                onEnvelope(l, NET_CH_RELIABLE, msg, n);
                if (!l->used)
                {
                    return;
                }
            }
            break;
        }
        case LAN_ACK:
        {
            const u32 ack = netReadU32(r);
            if (!r->failed)
            {
                netReliableOnAck(&l->rel, ack);
            }
            break;
        }
        case LAN_DATAGRAM:
            onEnvelope(l, NET_CH_UNRELIABLE, r->data + r->pos, netReaderRemaining(r));
            break;
        case LAN_PING:
        {
            u8 buf[16];
            NetWriter w;
            const u32 stamp = netReadU32(r);
            beginPacket(&w, buf, sizeof(buf), LAN_PONG);
            netWriteU32(&w, stamp);
            sendPacket(&l->addr, &w);
            break;
        }
        case LAN_PONG:
        {
            const u32 stamp = netReadU32(r);
            if (!r->failed)
            {
                pushEvent(NET_EV_RTT, l->peer, NULL, (s32) ((u32) now - stamp));
            }
            break;
        }
        case LAN_BYE:
            if (s.role == LAN_ROLE_HOST)
            {
                hostDropLink(l, "said goodbye");
            }
            else
            {
                closeSession("the host closed the lobby");
            }
            break;
        default:
            break;
    }
}

static void onPacket(const NetAddress *from, const u8 *data, s32 len)
{
    NetReader r;
    LanLink *l;
    u8 kind;

    netReaderInit(&r, data, len);
    if (netReadU32(&r) != LAN_MAGIC)
    {
        return;   /* not ours */
    }
    kind = netReadU8(&r);

    switch (kind)
    {
        case LAN_DISCOVER:
            if (s.role == LAN_ROLE_HOST)
            {
                hostOnDiscover(from, &r);
            }
            return;
        case LAN_HELLO:
            if (s.role == LAN_ROLE_HOST)
            {
                hostOnHello(from, &r);
            }
            return;
        case LAN_ADVERT:
            guestOnAdvert(from, &r);
            return;
        case LAN_WELCOME:
            guestOnWelcome(from, &r);
            return;
        case LAN_REFUSE:
            guestOnRefuse(&r);
            return;
        default:
            break;
    }
    l = linkByAddr(from);
    if (l != NULL)
    {
        onLinkPacket(l, kind, &r);
    }
}

/* ---- timers ------------------------------------------------------------------------------------ */

static void serviceLinks(f64 now)
{
    s32 i;

    for (i = 0; i < LAN_MAX_LINKS; i++)
    {
        LanLink *l = &s.links[i];
        if (!l->used)
        {
            continue;
        }
        if (now - l->lastHeardMs > LAN_TIMEOUT_MS)
        {
            if (s.role == LAN_ROLE_HOST)
            {
                hostDropLink(l, "timed out");
                continue;
            }
            closeSession("lost the connection to the host");
            return;
        }
        netReliableFlush(&l->rel, now, emitReliable, l);
        if (netReliableTakeAckDue(&l->rel))
        {
            u8 buf[16];
            NetWriter w;
            beginPacket(&w, buf, sizeof(buf), LAN_ACK);
            netWriteU32(&w, netReliableAck(&l->rel));
            sendPacket(&l->addr, &w);
        }
        if (now - l->lastPingMs >= LAN_PING_EVERY_MS)
        {
            u8 buf[16];
            NetWriter w;
            l->lastPingMs = now;
            beginPacket(&w, buf, sizeof(buf), LAN_PING);
            netWriteU32(&w, (u32) now);
            sendPacket(&l->addr, &w);
        }
    }
}

static void serviceJoin(f64 now)
{
    if (s.role != LAN_ROLE_JOINING)
    {
        return;
    }
    if (s.bhWaiting)
    {   /* no address to greet yet: Beholder answers with NET_BH_JOIN_READY / _FAILED */
        if (now - s.joinStartMs > LAN_BH_JOIN_GIVE_UP_MS)
        {
            resetSession();
            pushEvent(NET_EV_ERROR, 0, "the online room did not answer", 0);
        }
        return;
    }
    if (now - s.joinStartMs > LAN_JOIN_GIVE_UP_MS)
    {
        char addr[NET_LOBBY_ID_MAX + 1], text[NET_EVENT_TEXT_MAX];
        netAddressFormat(&s.joinAddr, addr, sizeof(addr));
        snprintf(text, sizeof(text), "no lobby answered at %s", addr);
        resetSession();
        pushEvent(NET_EV_ERROR, 0, text, 0);
    }
    else if (now - s.lastHelloMs >= LAN_HELLO_EVERY_MS)
    {
        guestSendHello();
    }
}

static void serviceList(f64 now)
{
    NetEvent e;

    if (!s.listing || now < s.listUntilMs)
    {
        return;
    }
    if (s.bhListing && now < s.bhListUntilMs)
    {
        return;   /* the online rooms are still on their way */
    }
    if (s.bhListing)
    {
        netLog("beholder: no room list in %.0f s - showing LAN lobbies only", LAN_BH_LIST_WAIT_MS / 1000.0);
        s.bhListing = 0;
    }
    s.listing = 0;
    e = netEventMake(NET_EV_LOBBY_LIST, 0, NULL);
    e.lobbies = s.found;
    e.lobbyCount = s.foundCount;
    netEventQueuePush(&s.events, &e);
}

/* ---- NetTransport ------------------------------------------------------------------------------- */

static void lanOpen(const char *build, const char *playerName)
{
    snprintf(s.build, sizeof(s.build), "%s", build);
    snprintf(s.name, sizeof(s.name), "%s", playerName);
    pushEvent(NET_EV_READY, 0, NULL, 0);
}

static void lanHost(const char *lobbyName, s32 maxPlayers)
{
    NetEvent e;

    closeSession(NULL);
    if (!openHostSocket())
    {
        pushEvent(NET_EV_ERROR, 0, "could not open a LAN port (27077-27080)", 0);
        return;
    }
    snprintf(s.lobbyName, sizeof(s.lobbyName), "%s", lobbyName);
    memset(s.bhRelayFrom, 0, sizeof(s.bhRelayFrom));
    s.role = LAN_ROLE_HOST;
    s.self = LAN_HOST_ID;
    s.nextPeerId = LAN_HOST_ID + 1;
    s.lobbyKey = (u32) netCoreNowMs() * 2654435761u ^ ((u32) s.sock.port << 16);
    s.maxPlayers = (maxPlayers > 0 && maxPlayers <= LAN_MAX_LINKS + 1) ? maxPlayers : LAN_MAX_LINKS + 1;

    e = netEventMake(NET_EV_JOINED, 0, s.lobbyName);
    e.self = LAN_HOST_ID;
    e.host = LAN_HOST_ID;
    snprintf(e.lobbyId, sizeof(e.lobbyId), "port %u", s.sock.port);
    netEventQueuePush(&s.events, &e);
    netLog("lan: hosting \"%s\" on UDP port %u", s.lobbyName, s.sock.port);
    netBhHostStart(s.lobbyName, s.build, s.maxPlayers, s.sock.port, s.lobbyKey);   /* and online, when Beholder is there */
}

/* an online room: Beholder introduces us, then the HELLO goes where it says */
static void lanJoinOnline(const char *roomId)
{
    if (!netBhAvailable())
    {
        pushEvent(NET_EV_ERROR, 0, "online rooms are not available (no beholder.dll)", 0);
        return;
    }
    if (!openSocket(0))
    {
        pushEvent(NET_EV_ERROR, 0, "could not open a UDP socket", 0);
        return;
    }
    s.role = LAN_ROLE_JOINING;
    s.joinNonce = (u32) netCoreNowMs() ^ ((u32) s.sock.port << 16);
    s.joinStartMs = netCoreNowMs();
    memset(&s.joinAddr, 0, sizeof(s.joinAddr));
    s.bhWaiting = 1;
    s.bhJoinRelayed = 0;
    if (!netBhJoin(roomId, s.build, s.name, s.sock.port))
    {
        resetSession();
        pushEvent(NET_EV_ERROR, 0, "could not ask for the online room", 0);
    }
}

static void lanJoin(const char *lobbyId)
{
    closeSession(NULL);
    if (strncmp(lobbyId, NET_BH_ID_PREFIX, sizeof(NET_BH_ID_PREFIX) - 1) == 0)
    {
        lanJoinOnline(lobbyId + sizeof(NET_BH_ID_PREFIX) - 1);
        return;
    }
    if (!netAddressParse(lobbyId, LAN_PORT_FIRST, &s.joinAddr))
    {
        pushEvent(NET_EV_ERROR, 0, "not an address: use IP or IP:port", 0);
        return;
    }
    if (!openSocket(0))
    {
        pushEvent(NET_EV_ERROR, 0, "could not open a UDP socket", 0);
        return;
    }
    s.role = LAN_ROLE_JOINING;
    s.joinNonce = (u32) netCoreNowMs() ^ ((u32) s.sock.port << 16);
    s.joinStartMs = netCoreNowMs();
    guestSendHello();
}

static void lanList(void)
{
    u8 buf[96];
    NetWriter w;
    s32 i;

    if (s.role == LAN_ROLE_NONE && !openSocket(0))
    {
        pushEvent(NET_EV_ERROR, 0, "could not open a UDP socket", 0);
        return;
    }
    s.listing = 1;
    s.foundCount = 0;
    s.listUntilMs = netCoreNowMs() + LAN_LIST_WAIT_MS;
    if (netBhAvailable())
    {
        s.bhListing = 1;
        s.bhListUntilMs = netCoreNowMs() + LAN_BH_LIST_WAIT_MS;
        netBhRefresh();
    }

    beginPacket(&w, buf, sizeof(buf), LAN_DISCOVER);
    netWriteString(&w, s.build);
    for (i = 0; i < LAN_PORT_COUNT; i++)
    {
        const NetAddress all = netAddressBroadcast((u16) (LAN_PORT_FIRST + i));
        const NetAddress here = netAddressLoopback((u16) (LAN_PORT_FIRST + i));
        sendPacket(&all, &w);
        sendPacket(&here, &w);   /* broadcasts may not loop back to this machine */
    }
}

static void lanLeave(void)
{
    closeSession(NULL);
}

static void lanAdvertise(s32 players, s32 maxPlayers)
{
    /* LAN adverts are answered live from the links; Beholder's listing is told */
    (void) maxPlayers;
    if (s.role == LAN_ROLE_HOST)
    {
        netBhHostUpdate(players, NULL);
    }
}

/* what Beholder reported since the last pump */
static void serviceBeholder(void)
{
    NetBhEvent e;
    char addr[NET_LOBBY_ID_MAX + 1];
    s32 guard;

    for (guard = 0; guard < 32 && netBhPollEvent(&e); guard++)
    {
        netAddressFormat(&e.addr, addr, sizeof(addr));
        switch (e.type)
        {
            case NET_BH_HOSTING:
                netLog("beholder: room online, id %s (NAT %s)", e.text, e.name);
                break;
            case NET_BH_HOST_ERROR:
                netLog("beholder: host: %s", e.text);
                break;
            case NET_BH_PEER_INCOMING:
                /* its HELLO follows from addr; the punch probes already opened our side */
                netLog("beholder: %s is joining from %s (%s)", e.name, addr, e.text[0] ? e.text : "direct");
                if (strcmp(e.text, "relay") == 0)
                {
                    s.bhRelayFrom[s.bhRelayNext] = e.addr;
                    s.bhRelayNext = (s.bhRelayNext + 1) % LAN_MAX_LINKS;
                }
                break;
            case NET_BH_JOIN_READY:
                if (s.role == LAN_ROLE_JOINING && s.bhWaiting)
                {
                    netLog("beholder: the host answered at %s (%s)", addr, e.text[0] ? e.text : "direct");
                    s.bhJoinRelayed = strcmp(e.text, "relay") == 0;
                    s.bhWaiting = 0;
                    s.joinAddr = e.addr;
                    s.joinStartMs = netCoreNowMs();
                    guestSendHello();
                }
                break;
            case NET_BH_JOIN_FAILED:
                netLog("beholder: join failed: %s", e.text);
                if (s.role == LAN_ROLE_JOINING && s.bhWaiting)
                {
                    char why[NET_EVENT_TEXT_MAX];
                    if (strstr(e.text, "NOT_FOUND") != NULL)
                    {   /* Beholder: the room stopped checking in (its host crashed or
                         * lost its link) - say so, and drop it from the list */
                        snprintf(why, sizeof(why), "that room is no longer online");
                        netBhRefresh();
                    }
                    else
                    {
                        snprintf(why, sizeof(why), "online room: %s", e.text);
                    }
                    s.bhWaiting = 0;
                    resetSession();
                    pushEvent(NET_EV_ERROR, 0, why, 0);
                }
                break;
            case NET_BH_ROOMS_UPDATED:
                if (s.bhListing)
                {
                    NetLobbyEntry rooms[NET_LOBBY_LIST_MAX];
                    u32 keys[NET_LOBBY_LIST_MAX];
                    const s32 n = netBhRooms(s.build, rooms, keys, NET_LOBBY_LIST_MAX);
                    s32 i, j, same = 0;
                    for (i = 0; i < n; i++)
                    {
                        for (j = 0; j < s.foundCount; j++)
                        {
                            if ((keys[i] != 0) ? (s.foundKey[j] == keys[i]) : sameRoom(&s.found[j], &rooms[i]))
                            {
                                break;   /* found on LAN already: the direct way in is kept */
                            }
                        }
                        if (j < s.foundCount)
                        {
                            same++;
                            continue;
                        }
                        if (s.foundCount < NET_LOBBY_LIST_MAX)
                        {
                            s.foundKey[s.foundCount] = keys[i];
                            s.foundLoopback[s.foundCount] = 0;
                            s.found[s.foundCount++] = rooms[i];
                        }
                    }
                    s.bhListing = 0;
                    netLog("beholder: %d online room(s) for this build (%d also on LAN)", (int) n, (int) same);
                }
                break;
            case NET_BH_ROOMS_FAILED:
                if (s.bhListing)
                {
                    netLog("beholder: room list failed: %s", e.text);
                    s.bhListing = 0;
                }
                break;
            default:
                break;
        }
    }
}

static void lanUpdate(void)
{
    static u8 buf[LAN_DATAGRAM_MAX];
    const f64 now = netCoreNowMs();
    s32 guard;

    for (guard = 0; guard < 512 && s.sock.open; guard++)
    {
        NetAddress from;
        const s32 n = netSocketRecvFrom(&s.sock, &from, buf, sizeof(buf));
        if (n < 0)
        {
            break;
        }
        if (netBhOnPacket(buf, n, &from))
        {
            continue;   /* Beholder's (STUN, punch probes, relay control) */
        }
        onPacket(&from, buf, n);
    }
    if (s.sock.open)
    {
        netBhFlush(&s.sock);
    }
    serviceBeholder();
    serviceJoin(now);
    serviceLinks(now);
    serviceList(now);
}

static s32 lanPollEvent(NetEvent *out)
{
    return netEventQueuePop(&s.events, out);
}

static void lanSend(s32 peer, NetChannel ch, const u8 *data, s32 len)
{
    s32 i;

    if (s.role == LAN_ROLE_GUEST)
    {   /* everything goes through the host, which relays */
        LanLink *host = linkByPeer(LAN_HOST_ID);
        if (host != NULL)
        {
            sendEnvelope(host, ch, LAN_ENV_APP, s.self, peer, data, len);
        }
        return;
    }
    if (s.role != LAN_ROLE_HOST)
    {
        return;
    }
    for (i = 0; i < LAN_MAX_LINKS; i++)
    {
        LanLink *l = &s.links[i];
        if (l->used && (peer == 0 || peer == l->peer))
        {
            sendEnvelope(l, ch, LAN_ENV_APP, LAN_HOST_ID, peer, data, len);
        }
    }
}

static s32 lanRecv(s32 *fromPeer, NetChannel *ch, u8 *buf, s32 cap)
{
    return netMessageQueuePop(&s.inbox, 0.0, fromPeer, ch, buf, cap);
}

static const NetTransport sLan = {
    "lan",
    lanOpen, lanHost, lanJoin, lanList, lanLeave, lanAdvertise,
    lanUpdate, lanPollEvent, lanSend, lanRecv
};

const NetTransport *netTransportLan(void)
{
    return &sLan;
}

#else /* __EMSCRIPTEN__: browsers have no UDP */

const NetTransport *netTransportLan(void)
{
    return NULL;
}

#endif
