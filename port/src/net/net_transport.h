/**
 * net_transport.h - the seam between the game's netcode and the network.
 *
 * Everything above this interface (lobby, match, lockstep) is the same on
 * every platform. A transport only moves bytes between the players of one
 * lobby and reports what happened to that lobby. Implementations:
 *
 *   net_transport_web.c       browser: WebRTC data channels + a small
 *                             signaling server (port/web/net.js) - __EMSCRIPTEN__
 *   net_transport_lan.c       desktop: UDP on the local network, the host is
 *                             the hub, LAN discovery by broadcast - not web
 *   net_transport_loopback.c  any: a simulated second player (tests)
 *
 * Contract:
 *   - Peers are identified by positive ids the transport assigns; the host's
 *     id comes with NET_EV_JOINED. Peer 0 in send() means "everyone else".
 *   - NET_CH_RELIABLE delivers every message, in order, per sender.
 *     NET_CH_UNRELIABLE may drop or reorder; it must not duplicate a message
 *     into a different one, and is meant for redundant, time-critical data.
 *   - Nothing calls back into the game: the core polls events and messages
 *     (update / pollEvent / recv) from the main loop, once per pump.
 */
#ifndef NET_TRANSPORT_H
#define NET_TRANSPORT_H

#include <ultra64.h>

#define NET_NAME_MAX        20   /* player and host names, without terminator */
#define NET_LOBBY_NAME_MAX  31
#define NET_LOBBY_ID_MAX    47   /* "ABCDE" (web) or "192.168.1.20:27077" (LAN) */
#define NET_LOBBY_LIST_MAX  32
#define NET_EVENT_TEXT_MAX  96

typedef enum NetChannel
{
    NET_CH_RELIABLE = 0,
    NET_CH_UNRELIABLE = 1
} NetChannel;

typedef enum NetLinkKind
{
    NET_LINK_CONNECTING = 0,
    NET_LINK_DIRECT,      /* peer to peer */
    NET_LINK_RELAYED,     /* through a relay (the web server, or the LAN host) */
    NET_LINK_SELF
} NetLinkKind;

typedef struct NetLobbyEntry
{
    char id[NET_LOBBY_ID_MAX + 1];       /* what join() takes */
    char name[NET_LOBBY_NAME_MAX + 1];
    char host[NET_NAME_MAX + 1];
    s32 players;
    s32 max;
} NetLobbyEntry;

typedef enum NetEventType
{
    NET_EV_NONE = 0,
    NET_EV_READY,         /* open() finished: host / join / list may follow */
    NET_EV_LOBBY_LIST,    /* list() answered: lobbies / lobbyCount */
    NET_EV_JOINED,        /* in a lobby: self, host, lobbyId, text = lobby name */
    NET_EV_PEER_PRESENT,  /* peer was already there when we joined: peer, text = name */
    NET_EV_PEER_JOINED,   /* peer, text = name */
    NET_EV_PEER_LEFT,     /* peer */
    NET_EV_LINK,          /* peer, value = NetLinkKind */
    NET_EV_RTT,           /* peer, value = round trip in ms */
    NET_EV_CLOSED,        /* the lobby is gone; text = why */
    NET_EV_ERROR          /* text = what went wrong */
} NetEventType;

typedef struct NetEvent
{
    NetEventType type;
    s32 peer;
    s32 self;
    s32 host;
    s32 value;
    char lobbyId[NET_LOBBY_ID_MAX + 1];
    char text[NET_EVENT_TEXT_MAX];
    const NetLobbyEntry *lobbies;   /* NET_EV_LOBBY_LIST: owned by the transport, valid until the next poll */
    s32 lobbyCount;
} NetEvent;

typedef struct NetTransport
{
    const char *name;

    /** Get ready to host / join / list as `playerName`; `build` identifies the
     *  game binary (only identical builds may play together). NET_EV_READY or
     *  NET_EV_ERROR follows. */
    void (*open)(const char *build, const char *playerName);

    void (*host)(const char *lobbyName, s32 maxPlayers);
    void (*join)(const char *lobbyId);
    void (*list)(void);
    void (*leave)(void);

    /** Host: what other players see about this lobby in their lists. */
    void (*advertise)(s32 players, s32 maxPlayers);

    /** Once per pump: timers, resends, keepalives, socket reads. */
    void (*update)(void);

    s32 (*pollEvent)(NetEvent *out);   /* 1 = an event was written */

    void (*send)(s32 peer, NetChannel ch, const u8 *data, s32 len);

    /** Next received message: its length (bytes written to buf), or -1. */
    s32 (*recv)(s32 *fromPeer, NetChannel *ch, u8 *buf, s32 cap);
} NetTransport;

/* The transports this build has (NULL where unavailable). */
const NetTransport *netTransportWeb(void);
const NetTransport *netTransportLan(void);
const NetTransport *netTransportLoopback(void);

#endif /* NET_TRANSPORT_H */
