/**
 * port_net.h - online play: the only netcode header game code includes.
 *
 * Implemented by port/src/net (see net_core.h for the architecture). The same
 * API works on every platform: the browser build plays over WebRTC with a
 * small signaling server, the desktop builds over UDP on the local network.
 */
#ifndef PORT_NET_H
#define PORT_NET_H

#include <ultra64.h>

enum
{
    PORTNET_OFF = 0,     /* never used online this session */
    PORTNET_IDLE,        /* not in a lobby */
    PORTNET_CONNECTING,  /* hosting / joining / listing in progress */
    PORTNET_LOBBY        /* in a lobby (host or guest) */
};

enum
{
    PORTNET_LINK_CONNECTING = 0,
    PORTNET_LINK_DIRECT,  /* peer to peer */
    PORTNET_LINK_RELAY,   /* through a relay (web server, or the LAN host) */
    PORTNET_LINK_SELF
};

typedef struct
{
    const char *name;
    s32 ready, isHost, isYou, link, rtt;
} PortNetMemberInfo;

typedef struct
{
    const char *id, *name, *host;
    s32 players, max;
} PortNetLobbyInfo;

/* ---- lobby (menus) ----------------------------------------------------------- */
void portNetTick(void);                 /* once per pump (pcsched.c) */
s32  portNetState(void);                /* PORTNET_* */
s32  portNetInLobby(void);
const char *portNetTransportName(void); /* "web", "lan", "loopback" */

void portNetSetName(const char *name);
const char *portNetName(void);

void portNetHost(const char *lobbyName);
void portNetJoin(const char *lobbyId);
void portNetListLobbies(void);          /* results: portNetLobbyCount / portNetLobbyGet */
void portNetLeave(void);
/* what leaving MULTIPLAYER (or the game) does to the room, for the player:
 * "Exiting multiplayer, server closed" (hosting), "..., left the server"
 * (seated or joining), NULL with no room */
const char *portNetExitMessage(void);

s32  portNetIsHost(void);
const char *portNetLobbyId(void);
const char *portNetLobbyName(void);
const char *portNetStatus(void);        /* the last notable event, for the UI */
s32  portNetStatusVersion(void);        /* changes with every new status: "did something happen?" */

s32  portNetMemberCount(void);
s32  portNetMemberInSlot(s32 slot, PortNetMemberInfo *out);
s32  portNetLocalSlot(void);            /* your player index, -1 = not assigned yet */

void portNetSetReady(s32 ready);
s32  portNetGetReady(void);
s32  portNetAllReady(void);             /* every guest READY: the host may START */

void portNetChatSend(const char *text);
const char *portNetChatLine(s32 newestFirst);
s32 portNetChatCount(void);   /* lines so far (the HUD chat times each new one) */

/* what happened to the lobby, for the game to act on (oldest first) */
enum
{
    PORTNET_NOTICE_PLAYER_LEFT = 1,   /* slot, name: someone else left or dropped */
    PORTNET_NOTICE_ROOM_CLOSED        /* text: the lobby is gone (the host left, or the link died) */
};

typedef struct
{
    s32 type;
    s32 slot;
    char name[24];
    char text[96];
} PortNetNotice;

s32  portNetPollNotice(PortNetNotice *out);

/* the lobby's settings: opaque bytes the host owns and everyone receives */
void portNetPublishSettings(const u8 *data, s32 len);   /* host only */
const u8 *portNetSettings(s32 *len);
s32  portNetSettingsVersion(void);                      /* changes with them */

/* each member's own state: opaque bytes a player owns about themselves */
void portNetPublishMemberState(const u8 *data, s32 len);   /* this machine's */
const u8 *portNetMemberState(s32 slot, s32 *len);         /* NULL = nobody there / nothing yet */
s32  portNetMemberStateVersion(void);                     /* changes with any of them */

s32  portNetLobbyCount(void);
s32  portNetLobbyGet(s32 i, PortNetLobbyInfo *out);
s32  portNetLobbyListVersion(void);     /* changes when a list arrives (an empty one too) */

/* ---- match (game hooks) ----------------------------------------------------------- */
void portNetHostStartMatch(void);                 /* the setup's START, host only */
s32  portNetTakeMatchStart(u8 *buf, s32 cap);     /* front.c, every menu frame */
s32  portNetMatchCapture(u8 *out, s32 cap);       /* front.c implements: pack the match */
void portNetStageBegin(s32 stage);                /* boss.c, stage load */
void portNetStageEnd(void);                       /* boss.c, stage unload */
s32  portNetMatchActive(void);
void portNetEndMatch(void);                       /* leave the match: it ends for all, the room stays */
s32  portNetTakeMatchEnd(void);
s32  portNetWaitingFor(s32 *slot, s32 *ms);         /* 1 while a match tick waits on a player's input */                    /* port_netpolicy.c: 1 once when the match was ended */
s32  portNetTickReady(void);                      /* boss.c tick admission */

/* per-player input for the tick being simulated (input_pc.c, bondview2.c) */
s32  portNetFrameDigitalMove(s32 player, s32 *dx, s32 *dy);
void portNetFrameMouse(s32 player, f32 *dx, f32 *dy, s32 *direct, f32 *yawdeg, f32 *pitchdeg);
f32  portNetFrameAimScale(s32 player);

/* ---- console ------------------------------------------------------------------------- */
void portNetConsole(const char *sub, const char *rest);

#endif /* PORT_NET_H */
