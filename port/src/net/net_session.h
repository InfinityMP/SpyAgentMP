/**
 * net_session.h - the lobby: who is in it, which player each one is, who is
 * READY, and the chat.
 *
 * LAN-style authority: the HOST assigns player slots (itself = slot 0) and
 * keeps everyone's READY flag, broadcasting the result (NET_MSG_LOBBY_STATE);
 * guests only send their own READY. Names come from the transport's join
 * events, so lobby state messages carry peer ids only.
 */
#ifndef NET_SESSION_H
#define NET_SESSION_H

#include <ultra64.h>
#include "net_codec.h"
#include "net_transport.h"

#define NET_MAX_PLAYERS 4
#define NET_CHAT_LINES  12
#define NET_CHAT_MAX    80
#define NET_MEMBER_STATE_MAX 128   /* a member's own choices, opaque (e.g. their character) */

typedef enum NetSessionState
{
    NET_SESSION_OFF = 0,     /* never used this run */
    NET_SESSION_IDLE,        /* not in a lobby */
    NET_SESSION_OPENING,     /* waiting for the transport: host / join / list */
    NET_SESSION_LOBBY        /* in a lobby, host or guest */
} NetSessionState;

typedef struct NetMember
{
    s32 id;                          /* transport peer id; 0 = empty */
    char name[NET_NAME_MAX + 1];
    s32 slot;                        /* player index, -1 = not assigned yet */
    s32 ready;
    NetLinkKind link;
    s32 rtt;                         /* ms, -1 = unknown */
    u8 state[NET_MEMBER_STATE_MAX];  /* what this member published about themselves */
    s32 stateLen;
} NetMember;

/* ---- requests --------------------------------------------------------------- */
void netSessionSetName(const char *name);
const char *netSessionName(void);
void netSessionHost(const char *lobbyName);
void netSessionJoin(const char *lobbyId);
void netSessionList(void);
void netSessionLeave(void);
void netSessionSetReady(s32 ready);
void netSessionSay(const char *text);

/* ---- state -------------------------------------------------------------------- */
NetSessionState netSessionState(void);
s32 netSessionIsHost(void);
s32 netSessionSelf(void);                 /* this machine's peer id */
s32 netSessionHostPeer(void);
const char *netSessionLobbyId(void);
const char *netSessionLobbyName(void);
const char *netSessionStatus(void);
void netSessionSetStatus(const char *fmt, ...);
s32 netSessionStatusVersion(void);       /* changes with every status message */
s32 netSessionLobbyListVersion(void);    /* changes with every lobby list received */

s32 netSessionMemberCount(void);
const NetMember *netSessionMember(s32 peer);
const NetMember *netSessionMemberInSlot(s32 slot);
s32 netSessionLocalSlot(void);
s32 netSessionSlotOfPeer(s32 peer);      /* -1 = not a member / no slot */
s32 netSessionPeerInSlot(s32 slot);      /* 0 = nobody */
s32 netSessionReady(void);
s32 netSessionAllGuestsReady(void);      /* 2+ members, every guest READY */

const char *netSessionChatLine(s32 newestFirst);   /* NULL past the history */
s32 netSessionChatCount(void);                      /* lines so far */

s32 netSessionLobbyCount(void);
const NetLobbyEntry *netSessionLobby(s32 i);

/* ---- what happened to the lobby, for the game to act on ----------------------- */
typedef enum NetNoticeType
{
    NET_NOTICE_NONE = 0,
    NET_NOTICE_PLAYER_LEFT,     /* slot, name: someone else left or dropped */
    NET_NOTICE_ROOM_CLOSED      /* text: the lobby is gone (the host left, or we lost it) */
} NetNoticeType;

typedef struct NetNotice
{
    NetNoticeType type;
    s32 slot;
    char name[NET_NAME_MAX + 1];
    char text[NET_EVENT_TEXT_MAX];
} NetNotice;

/** The next notice, oldest first: 1 = one was written. */
s32 netSessionPollNotice(NetNotice *out);

/* ---- the lobby's settings: opaque bytes the host owns ------------------------ */
#define NET_SETTINGS_MAX 4096

/** Host: publish (sent now, and to everyone who joins later). */
void netSessionPublishSettings(const u8 *data, s32 len);

/** The settings in force (the host's), and a counter that changes with them. */
const u8 *netSessionSettings(s32 *len);
s32 netSessionSettingsVersion(void);

/* ---- each member's own state: opaque bytes every member owns about itself ----- */

/** Publish this machine's state (sent when it changes, and to whoever joins). */
void netSessionPublishMemberState(const u8 *data, s32 len);

/** A counter that changes whenever any member's state does. */
s32 netSessionMemberStateVersion(void);

/* ---- from the core ------------------------------------------------------------ */
void netSessionOnEvent(const NetEvent *e);
void netSessionOnMessage(s32 fromPeer, u8 type, NetReader *r);

#endif /* NET_SESSION_H */
