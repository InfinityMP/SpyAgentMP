/**
 * ov_bridge.h - between the overlay's UI (render thread) and the netcode
 * (sim thread). The UI never calls the netcode: it pushes commands, which the
 * sim thread runs in portOverlaySimTick, and reads a snapshot the sim thread
 * refreshes there. Both sides go through one mutex.
 */
#ifndef OV_BRIDGE_H
#define OV_BRIDGE_H

#ifdef __cplusplus
extern "C" {
#endif

#define OV_ROOMS_MAX  32
#define OV_CHAT_LINES 12
#define OV_TEXT_MAX   96

typedef struct OvRoom
{
    char id[48];
    char name[32];
    char host[24];
    int players, max;
    int online;          /* listed by Beholder (else found on the LAN) */
} OvRoom;

typedef struct OvMember
{
    int used;
    char name[24];
    int ready, isHost, isYou, link, rtt;
} OvMember;

typedef struct OvSnapshot
{
    int netState;        /* PORTNET_* */
    int inLobby, isHost, ready, allReady, memberCount, matchActive;
    char name[24];
    char lobbyName[32];
    char lobbyId[48];
    char status[OV_TEXT_MAX];
    int statusVersion;
    OvMember members[4];
    OvRoom rooms[OV_ROOMS_MAX];
    int roomCount;
    int listVersion;     /* changes when a room list arrives */
    int searching;       /* a list was asked for and has not come back */
    char chat[OV_CHAT_LINES][OV_TEXT_MAX];   /* newest first */
    int chatCount;
    int beholder;        /* online rooms available (beholder.dll loaded) */
    int publish;         /* HOST also lists the room online */
    int soloMission;     /* in a single-player mission: HOST / JOIN wait */
} OvSnapshot;

enum OvCmdType
{
    OV_CMD_NAME = 1,     /* text */
    OV_CMD_HOST,         /* text = room name */
    OV_CMD_JOIN,         /* text = lobby id or address */
    OV_CMD_LIST,
    OV_CMD_LEAVE,
    OV_CMD_READY,        /* arg = 1 / 0 */
    OV_CMD_START,
    OV_CMD_SAY,          /* text */
    OV_CMD_PUBLISH       /* arg = 1 / 0 */
};

typedef struct OvCmd
{
    int type;
    int arg;
    char text[OV_TEXT_MAX];
} OvCmd;

void ovBridgePush(const OvCmd *cmd);    /* any thread */
void ovBridgeGet(OvSnapshot *out);      /* any thread */
void ovBridgeLock(void);                /* overlay.cpp: the bridge's mutex */
void ovBridgeUnlock(void);

/* overlay.cpp: open/close, for the bridge (overlay on = close after joining?) */
void ovUiRun(const OvSnapshot *snap, int *keepOpen);   /* overlay_ui.cpp, render thread */
void ovUiOpened(int tab, int page);                     /* overlay_ui.cpp, render thread */

#ifdef __cplusplus
}
#endif

#endif /* OV_BRIDGE_H */
