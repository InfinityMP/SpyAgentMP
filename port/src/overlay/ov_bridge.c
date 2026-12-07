/**
 * ov_bridge.c - the overlay's sim-thread side (see ov_bridge.h): runs the
 * UI's commands against the netcode and publishes its state for the UI.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "port_net.h"
#include "port_overlay.h"
#include "port_update.h"
#include "ov_bridge.h"
#include "../net/net_beholder.h"

#define OV_CMDS_MAX 16

void portConLogf(const char *fmt, ...);   /* port_console.c */
void portRequestQuit(void);               /* video.c */

static OvCmd sCmds[OV_CMDS_MAX];
static int sCmdCount;
static OvSnapshot sSnap;

/* sim-thread bookkeeping */
static int sSearching, sSearchListVersion, sSearchStatusVersion;
static int sMpSetupPending;     /* LOCAL: front.c takes the game to Rare's multiplayer setup */
static int sSoloMission;
static int sOverlayEnvPage, sOverlayEnvTab;
static volatile int sInternet;  /* MULTIPLAYER > INTERNET: the online tabs show */
static double sQuitAt;          /* QUIT GAME with a room: the window closes once its notice was read */

extern unsigned int SDL_GetTicks(void);   /* SDL2; SDL.h clashes with this file's headers */

static double nowSeconds(void)
{
    return (double) SDL_GetTicks() / 1000.0;
}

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

void portOverlaySetInternet(int on)
{
    sInternet = on != 0;
    lock();
    sSnap.internet = portOverlayInternet();   /* the UI's next frame already knows */
    unlock();
}

int portOverlayInternet(void)
{
    /* also in a room, or on the way into one, however it was reached */
    return sInternet || portNetInLobby() || portNetState() == PORTNET_CONNECTING || portNetMatchActive();
}   /* GE_OVERLAY=find|host|game|player|settings[,ticks] */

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
                portNetHost(c->text);
            }
            break;
        case OV_CMD_JOIN:
            if (!sSoloMission && !portNetInLobby())
            {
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
        case OV_CMD_GAMESET:
        case OV_CMD_OPTSET:
        case OV_CMD_OPTSTEP:
        case OV_CMD_CHAR:
        case OV_CMD_WSET_EDIT:
        case OV_CMD_WSET_SLOT:
        case OV_CMD_WSET_LOAD:
        case OV_CMD_WSET_SAVE:
        case OV_CMD_WSET_DELETE:
        case OV_CMD_BIND_DEV:
        case OV_CMD_BIND_MODE:
        case OV_CMD_BIND_ARM:
        case OV_CMD_BIND_CANCEL:
        case OV_CMD_BIND_CLEAR:
        case OV_CMD_BIND_RESET:
        case OV_CMD_LAYOUT_APPLY:
        case OV_CMD_LAYOUT_SAVE:
        case OV_CMD_LAYOUT_DELETE:
        case OV_CMD_MATCH_LOAD:
        case OV_CMD_MATCH_SAVE:
        case OV_CMD_MATCH_DELETE:
        case OV_CMD_PROF_SEAT:
        case OV_CMD_PROF_LOAD:
        case OV_CMD_PROF_SAVE:
        case OV_CMD_PROF_CLEAR:
        case OV_CMD_PROF_DELETE:
        case OV_CMD_RES_KEEP:
        case OV_CMD_ABORT:
            ovModelQueue(c);  /* game state: front.c's menu tick runs it, between frames */
            break;
        case OV_CMD_QUIT:
        {   /* video.c closes the window and flushes the saves; a room closes
             * first, and the player reads that before the window goes */
            const char *told = portNetExitMessage();
            if (told == NULL)
            {
                portRequestQuit();
                break;
            }
            portNetLeave();
            portOverlaySetInternet(0);
            portOverlayClose();
            portOverlayToast("", told, PORT_OVERLAY_TOP_RIGHT, 2.0f);
            sQuitAt = nowSeconds() + 1.6;
            break;
        }
        case OV_CMD_UPDATE_RESTART:
            /* the room closes as for QUIT GAME; then the updater waits for
             * this process to end, swaps the files and starts the game again */
            if (portUpdateLaunchSwap())
            {
                if (portNetExitMessage() != NULL)
                {
                    portNetLeave();
                    portOverlaySetInternet(0);
                }
                sQuitAt = nowSeconds() + 1.2;   /* the modal's REDEPLOYING line, read */
            }
            break;
        case OV_CMD_OPEN_URL:
            /* only web addresses; SDL hands it to the system (ShellExecute,
             * xdg-open; under Proton, Wine's browser bridge) */
            if (strncmp(c->text, "https://", 8) == 0)
            {
                extern int SDL_OpenURL(const char *url);   /* SDL.h clashes here */
                if (SDL_OpenURL(c->text) == 0)
                    portOverlayToast("", "Opened in your browser", PORT_OVERLAY_TOP_RIGHT, 3.0f);
                else
                    portOverlayToast("NO BROWSER", c->text, PORT_OVERLAY_TOP_RIGHT, 8.0f);
            }
            break;
        case OV_CMD_INVITE_SEEN:
        {
            extern s32 portOptFind(const char *key);           /* port_options.c */
            extern s32 portOptSetValue(s32 i, s32 v);          /* ...sets it and saves gemp.ini */
            portOptSetValue(portOptFind("community_invite"), 1);
            break;
        }
        case OV_CMD_LOCAL:
            if (!portNetInLobby() && portNetState() != PORTNET_CONNECTING)
            {
                sMpSetupPending = 1;   /* front.c: the multiplayer setup, offline */
                portOverlayClose();
            }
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

    {   /* the updater: the check at start, then its toasts */
        static int updStarted;
        if (!updStarted)
        {
            updStarted = 1;
            portUpdateStart();
        }
        portUpdateTick();
    }
    if (sQuitAt > 0.0 && nowSeconds() >= sQuitAt)
    {
        sQuitAt = 0.0;
        portRequestQuit();
    }

    {   /* GE_OVERLAY=find|host[,ticks]: open it by itself (screenshots, scripted tests) */
        static int pending = -1;
        static int ticks;
        if (pending < 0)
        {
            const char *e = getenv("GE_OVERLAY");
            const char *comma = (e != NULL) ? strchr(e, ',') : NULL;
            pending = (e != NULL && e[0] != '\0') ? 1 : 0;
            ticks = (comma != NULL) ? atoi(comma + 1) : 180;
            sOverlayEnvPage = (e != NULL && e[0] == 'h') ? PORT_OVERLAY_PAGE_HOST : (e != NULL && e[0] == 'c') ? PORT_OVERLAY_PAGE_CHARS : (e != NULL && e[0] == 'o') ? PORT_OVERLAY_PAGE_OSK : PORT_OVERLAY_PAGE_FIND;
            sOverlayEnvTab = (e == NULL) ? 0 : (e[0] == 'g' || e[0] == 'w') ? PORT_OVERLAY_TAB_GAME : (e[0] == 'p' || e[0] == 'c' || e[0] == 'o') ? PORT_OVERLAY_TAB_PLAYER
                           : e[0] == 's' ? PORT_OVERLAY_TAB_SETTINGS : PORT_OVERLAY_TAB_ONLINE;
        }
        if (pending && --ticks <= 0)
        {
            pending = 0;
            if (sOverlayEnvTab != PORT_OVERLAY_TAB_SETTINGS)
            {
                portOverlaySetInternet(1);   /* tests: the online tabs */
            }
            portOverlayOpen(sOverlayEnvTab, sOverlayEnvPage);
        }
    }

    {   /* once, a few seconds in: how to reach it */
        static int hintTicks = 240;
        if (hintTicks > 0 && --hintTicks == 0 && !portOverlayIsOpen())
        {
            portOverlayOpenHint(PORT_OVERLAY_TOP_RIGHT, 7.0f);   /* F1, or the pad shortcut, as the device in use shows it */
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
    /* online, the game stays on its folders: the room is the overlay's (GAME,
     * PLAYER, CONNECTION), and the host's START takes every machine in */


    {   /* the match starts: the overlay steps aside, play begins */
        static int wasActive;
        const int active = portNetMatchActive();
        if (active && !wasActive)
        {
            portOverlayClose();
        }
        wasActive = active;
    }

    if (!portOverlayIsOpen() && !portNetInLobby() && sSnap.netState == portNetState() && sSnap.internet == portOverlayInternet())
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
    snap.chatTotal = portNetChatCount();
    snap.beholder = netBhAvailable();
    snap.publish = netBhPublish();
    snap.soloMission = sSoloMission;
    snap.internet = portOverlayInternet();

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
