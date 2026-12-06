/**
 * ov_bridge.c - the overlay's sim-thread side (see ov_bridge.h): runs the
 * UI's commands against the netcode and publishes its state for the UI.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "port_net.h"
#include "port_overlay.h"
#include "ov_bridge.h"
#include "../net/net_beholder.h"

#define OV_CMDS_MAX 16

void portConLogf(const char *fmt, ...);   /* port_console.c */

static OvCmd sCmds[OV_CMDS_MAX];
static int sCmdCount;
static OvSnapshot sSnap;

/* sim-thread bookkeeping */
static int sSearching, sSearchListVersion, sSearchStatusVersion;
static int sWantSetup;          /* a HOST / JOIN from the overlay: take the game to the setup once in */
static int sMpSetupPending;     /* front.c takes it */
static int sSoloMission;
static int sOverlayEnvPage;

/* overlay.cpp's SDL mutex: this file stays free of SDL's headers, which clash
 * with the game's freestanding C headers */
static void lock(void)
{
    ovBridgeLock();
}

static void unlock(void)
{
    ovBridgeUnlock();
}

void ovBridgePush(const OvCmd *cmd)
{
    lock();
    if (sCmdCount < OV_CMDS_MAX)
    {
        sCmds[sCmdCount++] = *cmd;
    }
    unlock();
}

void ovBridgeGet(OvSnapshot *out)
{
    lock();
    *out = sSnap;
    unlock();
}

/* ---- sim thread ---------------------------------------------------------------------- */

static void beginSearch(void)
{
    sSearching = 1;
    sSearchListVersion = portNetLobbyListVersion();
    sSearchStatusVersion = portNetStatusVersion();
    portNetListLobbies();
}

static void runCommand(const OvCmd *c)
{
    static const char *const names[] = { "?", "name", "host", "join", "list", "leave", "ready", "start", "say", "publish" };
    if (c->type != OV_CMD_SAY)
    {
        portConLogf("ge: overlay: %s %s\n", (c->type > 0 && c->type < (int) (sizeof(names) / sizeof(names[0]))) ? names[c->type] : "?", c->text);
    }
    switch (c->type)
    {
        case OV_CMD_NAME:
            portNetSetName(c->text);
            break;
        case OV_CMD_HOST:
            if (!sSoloMission && !portNetInLobby())
            {
                sWantSetup = 1;
                portNetHost(c->text);
            }
            break;
        case OV_CMD_JOIN:
            if (!sSoloMission && !portNetInLobby())
            {
                sWantSetup = 1;
                portNetJoin(c->text);
            }
            break;
        case OV_CMD_LIST:
            if (!portNetInLobby() && portNetState() != PORTNET_CONNECTING)   /* listing ends a session */
            {
                beginSearch();
            }
            break;
        case OV_CMD_LEAVE:
            sWantSetup = 0;
            portNetLeave();
            break;
        case OV_CMD_READY:
            portNetSetReady(c->arg);
            break;
        case OV_CMD_START:
            if (portNetIsHost() && portNetAllReady())
            {
                portNetHostStartMatch();
            }
            break;
        case OV_CMD_SAY:
            portNetChatSend(c->text);
            break;
        case OV_CMD_PUBLISH:
            netBhSetPublish(c->arg);
            break;
        default:
            break;
    }
}

static void copyText(char *dst, size_t cap, const char *src)
{
    snprintf(dst, cap, "%s", (src != NULL) ? src : "");
}

void portOverlaySimTick(void)
{
    OvCmd cmds[OV_CMDS_MAX];
    int n, i;
    OvSnapshot snap;

    {   /* GE_OVERLAY=find|host[,ticks]: open it by itself (screenshots, scripted tests) */
        static int pending = -1;
        static int ticks;
        if (pending < 0)
        {
            const char *e = getenv("GE_OVERLAY");
            const char *comma = (e != NULL) ? strchr(e, ',') : NULL;
            pending = (e != NULL && e[0] != '\0') ? 1 : 0;
            ticks = (comma != NULL) ? atoi(comma + 1) : 180;
            sOverlayEnvPage = (e != NULL && e[0] == 'h') ? PORT_OVERLAY_PAGE_HOST : PORT_OVERLAY_PAGE_FIND;
        }
        if (pending && --ticks <= 0)
        {
            pending = 0;
            portOverlayOpen(PORT_OVERLAY_TAB_ONLINE, sOverlayEnvPage);
        }
    }

    lock();
    n = sCmdCount;
    memcpy(cmds, sCmds, sizeof(OvCmd) * (size_t) n);
    sCmdCount = 0;
    unlock();
    for (i = 0; i < n; i++)
    {
        runCommand(&cmds[i]);
    }

    if (sSearching && (portNetLobbyListVersion() != sSearchListVersion || portNetStatusVersion() != sSearchStatusVersion))
    {
        sSearching = 0;   /* a list arrived, or the network said why not */
    }
    if (sWantSetup && portNetInLobby())
    {
        sWantSetup = 0;
        sMpSetupPending = 1;
    }
    else if (sWantSetup && portNetState() != PORTNET_CONNECTING)
    {
        sWantSetup = 0;   /* refused / unreachable: nothing to set up */
    }

    if (!portOverlayIsOpen() && !portNetInLobby() && sSnap.netState == portNetState())
    {
        return;   /* closed and nothing online: the snapshot can wait */
    }

    memset(&snap, 0, sizeof(snap));
    snap.netState = portNetState();
    snap.inLobby = portNetInLobby();
    snap.isHost = portNetIsHost();
    snap.ready = portNetGetReady();
    snap.allReady = portNetAllReady();
    snap.memberCount = portNetMemberCount();
    snap.matchActive = portNetMatchActive();
    copyText(snap.name, sizeof(snap.name), portNetName());
    copyText(snap.lobbyName, sizeof(snap.lobbyName), portNetLobbyName());
    copyText(snap.lobbyId, sizeof(snap.lobbyId), portNetLobbyId());
    copyText(snap.status, sizeof(snap.status), portNetStatus());
    snap.statusVersion = portNetStatusVersion();
    for (i = 0; i < 4; i++)
    {
        PortNetMemberInfo mi;
        if (portNetMemberInSlot(i, &mi))
        {
            OvMember *m = &snap.members[i];
            m->used = 1;
            copyText(m->name, sizeof(m->name), mi.name);
            m->ready = mi.ready;
            m->isHost = mi.isHost;
            m->isYou = mi.isYou;
            m->link = mi.link;
            m->rtt = mi.rtt;
        }
    }
    for (i = 0; i < portNetLobbyCount() && snap.roomCount < OV_ROOMS_MAX; i++)
    {
        PortNetLobbyInfo li;
        if (portNetLobbyGet(i, &li))
        {
            OvRoom *r = &snap.rooms[snap.roomCount++];
            copyText(r->id, sizeof(r->id), li.id);
            copyText(r->name, sizeof(r->name), li.name);
            copyText(r->host, sizeof(r->host), li.host);
            r->players = li.players;
            r->max = li.max;
            r->online = strncmp(li.id, NET_BH_ID_PREFIX, sizeof(NET_BH_ID_PREFIX) - 1) == 0;
        }
    }
    snap.listVersion = portNetLobbyListVersion();
    snap.searching = sSearching;
    for (i = 0; i < OV_CHAT_LINES; i++)
    {
        const char *line = portNetChatLine(i);
        if (line == NULL)
        {
            break;
        }
        copyText(snap.chat[i], sizeof(snap.chat[i]), line);
        snap.chatCount++;
    }
    snap.beholder = netBhAvailable();
    snap.publish = netBhPublish();
    snap.soloMission = sSoloMission;

    lock();
    sSnap = snap;
    unlock();
}

void portOverlaySetSoloMission(int inSoloMission)
{
    sSoloMission = inSoloMission;
}

int portOverlayTakeMpSetup(void)
{
    const int take = sMpSetupPending;
    sMpSetupPending = 0;
    return take;
}
