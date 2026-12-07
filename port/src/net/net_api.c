/**
 * net_api.c - port_net.h, the netcode's public face, over the modules.
 * No logic lives here beyond translating between the two vocabularies.
 */
#include <stdio.h>
#include <stdlib.h>
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif
#include "port_net.h"
#include "net_core.h"
#include "net_frame.h"
#include "net_lockstep.h"
#include "net_match.h"
#include "net_session.h"

/* ---- lobby ------------------------------------------------------------------------- */

void netConsoleTick(void);   /* net_console.c */

void portNetTick(void)
{
    netCoreTick();
    netConsoleTick();
}

s32 portNetState(void)
{
    switch (netSessionState())
    {
        case NET_SESSION_IDLE:    return PORTNET_IDLE;
        case NET_SESSION_OPENING: return PORTNET_CONNECTING;
        case NET_SESSION_LOBBY:   return PORTNET_LOBBY;
        default:                  return PORTNET_OFF;
    }
}

s32 portNetInLobby(void)
{
    return netSessionState() == NET_SESSION_LOBBY;
}

const char *portNetTransportName(void)  { return netCoreTransport()->name; }
void portNetSetName(const char *name)   { netSessionSetName(name); }
const char *portNetName(void)           { return netSessionName(); }
void portNetHost(const char *lobbyName) { netSessionHost(lobbyName); }
void portNetJoin(const char *lobbyId)   { netSessionJoin(lobbyId); }
void portNetListLobbies(void)           { netSessionList(); }
void portNetLeave(void)                 { netSessionLeave(); }
const char *portNetExitMessage(void)
{
    if (!portNetInLobby() && portNetState() != PORTNET_CONNECTING)
    {
        return NULL;
    }
    return portNetIsHost() ? "Exiting multiplayer, server closed" : "Exiting multiplayer, left the server";
}
s32  portNetIsHost(void)                { return netSessionIsHost(); }
const char *portNetLobbyId(void)        { return netSessionLobbyId(); }
const char *portNetLobbyName(void)      { return netSessionLobbyName(); }
const char *portNetStatus(void)         { return netSessionStatus(); }
s32  portNetMemberCount(void)           { return netSessionMemberCount(); }
s32  portNetLocalSlot(void)             { return netSessionLocalSlot(); }
void portNetSetReady(s32 ready)         { netSessionSetReady(ready); }
s32  portNetGetReady(void)              { return netSessionReady(); }
s32  portNetAllReady(void)              { return netSessionAllGuestsReady(); }
void portNetChatSend(const char *text)  { netSessionSay(text); }
const char *portNetChatLine(s32 i)      { return netSessionChatLine(i); }
s32  portNetChatCount(void)             { return netSessionChatCount(); }
s32  portNetLobbyCount(void)            { return netSessionLobbyCount(); }
s32  portNetLobbyListVersion(void)      { return netSessionLobbyListVersion(); }
s32  portNetStatusVersion(void)         { return netSessionStatusVersion(); }
void portNetPublishSettings(const u8 *data, s32 len) { netSessionPublishSettings(data, len); }
const u8 *portNetSettings(s32 *len)     { return netSessionSettings(len); }
s32  portNetSettingsVersion(void)       { return netSessionSettingsVersion(); }
void portNetPublishMemberState(const u8 *data, s32 len) { netSessionPublishMemberState(data, len); }

s32 portNetPollNotice(PortNetNotice *out)
{
    NetNotice n;

    if (!netSessionPollNotice(&n))
    {
        return 0;
    }
    out->type = (n.type == NET_NOTICE_ROOM_CLOSED) ? PORTNET_NOTICE_ROOM_CLOSED : PORTNET_NOTICE_PLAYER_LEFT;
    out->slot = n.slot;
    snprintf(out->name, sizeof(out->name), "%s", n.name);
    snprintf(out->text, sizeof(out->text), "%s", n.text);
    return 1;
}
s32  portNetMemberStateVersion(void)    { return netSessionMemberStateVersion(); }

const u8 *portNetMemberState(s32 slot, s32 *len)
{
    const NetMember *m = netSessionMemberInSlot(slot);

    *len = (m != NULL) ? m->stateLen : 0;
    return (m != NULL && m->stateLen > 0) ? m->state : NULL;
}

static s32 linkToPublic(NetLinkKind k)
{
    switch (k)
    {
        case NET_LINK_DIRECT:  return PORTNET_LINK_DIRECT;
        case NET_LINK_RELAYED: return PORTNET_LINK_RELAY;
        case NET_LINK_SELF:    return PORTNET_LINK_SELF;
        default:               return PORTNET_LINK_CONNECTING;
    }
}

s32 portNetMemberInSlot(s32 slot, PortNetMemberInfo *out)
{
    const NetMember *m = netSessionMemberInSlot(slot);

    if (m == NULL)
    {
        return 0;
    }
    if (out != NULL)
    {
        out->name = m->name;
        out->ready = m->ready;
        out->isHost = (m->id == netSessionHostPeer());
        out->isYou = (m->id == netSessionSelf());
        out->link = linkToPublic(m->link);
        out->rtt = m->rtt;
    }
    return 1;
}

s32 portNetLobbyGet(s32 i, PortNetLobbyInfo *out)
{
    const NetLobbyEntry *e = netSessionLobby(i);

    if (e == NULL)
    {
        return 0;
    }
    out->id = e->id;
    out->name = e->name;
    out->host = e->host;
    out->players = e->players;
    out->max = e->max;
    return 1;
}

/* ---- match -------------------------------------------------------------------------- */

void portNetHostStartMatch(void)                 { netMatchHostStart(); }
s32  portNetTakeMatchStart(u8 *buf, s32 cap)     { return netMatchTakeStart(buf, cap); }
void portNetStageBegin(s32 stage)                { netMatchStageBegin(stage); }
void portNetStageEnd(void)                       { netMatchStageEnd(); }
s32  portNetMatchActive(void)                    { return netMatchActive(); }
void portNetEndMatch(void)                       { netMatchRequestEnd(); }
s32  portNetTakeMatchEnd(void)                    { return netMatchTakeEnd(); }
s32  portNetWaitingFor(s32 *slot, s32 *ms)
{
    f64 waited;
    if (!netLockstepWaiting(slot, &waited))
    {
        return 0;
    }
    *ms = (s32) waited;
    return 1;
}
/* WAIT IN THE FRAME: an input that is a little late used to cost a whole retrace
 * (boss.c waits for the next one) and then a catch-up burst - a visible hitch.
 * Give it up to NET_TICK_WAIT_MS first. The browser only receives network
 * messages between JS tasks, so it yields (emscripten_sleep); the desktop
 * transports poll their sockets inside netLockstepAdmit. */
#define NET_TICK_WAIT_MS 4.0

/* GE_NETWAIT=<ms>: the in-frame wait (0 = off, the old behaviour; for A/B tests) */
static f64 netTickWaitMs(void)
{
    static f64 ms = -1.0;

    if (ms < 0.0)
    {
        const char *e = getenv("GE_NETWAIT");
        ms = (e != NULL) ? (f64) atoi(e) : NET_TICK_WAIT_MS;
        if (ms < 0.0) ms = 0.0;
    }
    return ms;
}

/** Test hook (the browser's console / harness): the next match tick to run. */
#ifdef __EMSCRIPTEN__
EMSCRIPTEN_KEEPALIVE
#endif
s32 portNetDebugTick(void)
{
    return netLockstepActive() ? netLockstepStats().tick : -1;
}

s32 portNetTickReady(void)
{
    f64 until;

    if (netLockstepAdmit())
    {
        return 1;
    }
    until = netCoreNowMs() + netTickWaitMs();
    while (netCoreNowMs() < until)
    {
#ifdef __EMSCRIPTEN__
        emscripten_sleep(1);
#endif
        if (netLockstepAdmit())
        {
            return 1;
        }
    }
    return 0;
}

s32 portNetFrameDigitalMove(s32 player, s32 *dx, s32 *dy)
{
    const NetFrame *f = netLockstepFrame(player);
    *dx = (f != NULL) ? f->moveX : 0;
    *dy = (f != NULL) ? f->moveY : 0;
    return *dx != 0 || *dy != 0;
}

void portNetFrameMouse(s32 player, f32 *dx, f32 *dy, s32 *direct, f32 *yawdeg, f32 *pitchdeg)
{
    const NetFrame *f = netLockstepFrame(player);
    const s32 isDirect = (f != NULL) && f->mouseDirect;

    *dx = (f != NULL) ? f->lookX : 0.0f;
    *dy = (f != NULL) ? f->lookY : 0.0f;
    *direct = isDirect;
    *yawdeg = isDirect ? f->yaw : 0.0f;
    *pitchdeg = isDirect ? f->pitch : 0.0f;
}

f32 portNetFrameAimScale(s32 player)
{
    const NetFrame *f = netLockstepFrame(player);
    return (f != NULL && f->aimScale > 0.0f) ? f->aimScale : 1.0f;
}
