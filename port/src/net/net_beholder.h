/**
 * net_beholder.h - online rooms through Beholder (InfinityMP/beholder) for the
 * desktop LAN transport.
 *
 * Beholder lists hosted rooms and introduces a joiner to the host (NAT hole
 * punching). The game keeps its own UDP socket: Beholder's probes travel on
 * it, so after an introduction the joiner's ordinary HELLO reaches the host
 * through the hole the probes opened. Nothing else of the LAN protocol changes.
 *
 * The client library (beholder.dll, next to the game) is loaded at run time:
 * without it, or with GE_BEHOLDER=0, every call here is a no-op and the game
 * is LAN / direct-address only, as before.
 */
#ifndef NET_BEHOLDER_H
#define NET_BEHOLDER_H

#include <ultra64.h>
#include "net_socket.h"
#include "net_transport.h"

#define NET_BH_ID_PREFIX "bh:"   /* lobby ids of online rooms: "bh:<room id>" */

typedef enum NetBhEventType
{
    NET_BH_NONE = 0,
    NET_BH_HOSTING,        /* text = room id, name = NAT type */
    NET_BH_HOST_ERROR,     /* text = reason (the library keeps retrying) */
    NET_BH_PEER_INCOMING,  /* addr = where the joiner's HELLO will come from, name = its name */
    NET_BH_JOIN_READY,     /* addr = the host's address: send HELLO there */
    NET_BH_JOIN_FAILED,    /* text = reason */
    NET_BH_ROOMS_UPDATED,  /* netBhRooms has the new list */
    NET_BH_ROOMS_FAILED    /* text = reason */
} NetBhEventType;

typedef struct NetBhEvent
{
    NetBhEventType type;
    NetAddress addr;
    char text[160];
    char name[48];
} NetBhEvent;

/** 1 when the library is loaded and online rooms are on. Loads it on first call. */
s32 netBhAvailable(void);

/** Whether HOST also lists the room online (default on); LAN and addresses work either way. */
void netBhSetPublish(s32 on);
s32 netBhPublish(void);

/** Host: announce this lobby; `port` is the bound game socket, `lanKey` the key
 *  its LAN adverts carry (guests list a room found both ways once). */
void netBhHostStart(const char *lobbyName, const char *build, s32 maxPlayers, u16 port, u32 lanKey);
void netBhHostUpdate(s32 players, const char *mode);
void netBhHostStop(void);

/** Join `roomId` (without the prefix); `localPort` is the bound game socket. */
s32 netBhJoin(const char *roomId, const char *build, const char *name, u16 localPort);
void netBhCancelJoin(void);

/** Ask for the room list; NET_BH_ROOMS_UPDATED or NET_BH_ROOMS_FAILED follows. */
void netBhRefresh(void);

/** The last list, rooms of this build only, as lobby entries (id = "bh:<room id>").
 *  lanKeys[i] gets each room's LAN advert key (0 = none). Returns how many were written. */
s32 netBhRooms(const char *build, NetLobbyEntry *out, u32 *lanKeys, s32 cap);

/** Socket plumbing: 1 = the datagram was Beholder's (drop it). */
s32 netBhOnPacket(const u8 *data, s32 len, const NetAddress *from);
/** Send what the library has queued, on the game socket. */
void netBhFlush(NetSocket *sock);
s32 netBhPollEvent(NetBhEvent *out);

#endif /* NET_BEHOLDER_H */
