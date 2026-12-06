/**
 * net_console.c - the console's "net" command: drives the public API, for
 * testing and for players who prefer typing to menus.
 */
#include <stdlib.h>
#include <string.h>
#include "port_net.h"
#include "net_core.h"
#include "net_transport.h"

void netLoopbackSetLag(s32 ms);   /* net_transport_loopback.c */

static const char *const sLinkNames[] = { "connecting", "direct", "relayed", "you" };

/* "net auto <players>": hands-free lobby for quick sessions and scripted tests
 * (GE_CONCMD) - a guest is READY as soon as it is in, the host starts once
 * `players` are in and every guest is READY */
static s32 sAutoPlayers;

void netConsoleTick(void)
{
    if (sAutoPlayers <= 0 || !portNetInLobby() || portNetMatchActive())
    {
        return;
    }
    if (!portNetIsHost())
    {
        if (!portNetGetReady() && portNetLocalSlot() >= 0)
        {
            portNetSetReady(1);
        }
    }
    else if (portNetMemberCount() >= sAutoPlayers && portNetAllReady())
    {
        sAutoPlayers = 0;   /* once */
        portNetHostStartMatch();
    }
}

static void printStatus(void)
{
    s32 slot;

    netLog("%s transport | state %d | lobby %s \"%s\" | you are %s%s", portNetTransportName(), (int) portNetState(),
           portNetLobbyId()[0] != '\0' ? portNetLobbyId() : "-", portNetLobbyName(), portNetName(),
           portNetIsHost() ? " (host)" : "");
    for (slot = 0; slot < 4; slot++)
    {
        PortNetMemberInfo mi;
        if (portNetMemberInSlot(slot, &mi))
        {
            netLog("  P%d %-20s %s%s %s rtt %d ms", (int) slot + 1, mi.name, mi.ready ? "READY" : "unready",
                   mi.isHost ? " host" : "", sLinkNames[mi.link & 3], (int) mi.rtt);
        }
    }
    if (portNetState() != PORTNET_LOBBY)
    {
        netLog("commands: net name <you> | net host [name] | net list | net join <id> | net say <text> |"
               " net ready | net unready | net start | net leave | net transport <web|lan|loopback> |"
               " net auto [players] | net loop [lag ms]");
    }
}

static void useTransport(const char *which)
{
    const NetTransport *t = NULL;

    if (which == NULL)
    {
        netLog("transport: %s", portNetTransportName());
        return;
    }
    if (strcmp(which, "web") == 0)           t = netTransportWeb();
    else if (strcmp(which, "lan") == 0)      t = netTransportLan();
    else if (strcmp(which, "loopback") == 0) t = netTransportLoopback();
    if (t == NULL)
    {
        netLog("no \"%s\" transport in this build", which);
    }
    else if (!netCoreUseTransport(t))
    {
        netLog("leave the lobby first");
    }
}

static void startMatch(void)
{
    if (!portNetIsHost())
    {
        netLog("only the host starts the match");
    }
    else if (!portNetAllReady())
    {
        netLog("waiting for every player to be READY");
    }
    else
    {
        portNetHostStartMatch();
    }
}

void portNetConsole(const char *sub, const char *rest)
{
    if (sub == NULL || strcmp(sub, "status") == 0)       printStatus();
    else if (strcmp(sub, "name") == 0 && rest != NULL)   portNetSetName(rest);
    else if (strcmp(sub, "host") == 0)                   portNetHost(rest != NULL ? rest : "");
    else if (strcmp(sub, "join") == 0 && rest != NULL)   portNetJoin(rest);
    else if (strcmp(sub, "list") == 0)                   portNetListLobbies();
    else if (strcmp(sub, "leave") == 0)                  portNetLeave();
    else if (strcmp(sub, "ready") == 0)                  portNetSetReady(1);
    else if (strcmp(sub, "unready") == 0)                portNetSetReady(0);
    else if (strcmp(sub, "say") == 0 && rest != NULL)    portNetChatSend(rest);
    else if (strcmp(sub, "start") == 0)                  startMatch();
    else if (strcmp(sub, "transport") == 0)              useTransport(rest);
    else if (strcmp(sub, "auto") == 0)                   sAutoPlayers = (rest != NULL) ? atoi(rest) : 2;
    else if (strcmp(sub, "loop") == 0)
    {   /* a lobby with a simulated second player, then "net start" */
        useTransport("loopback");
        netLoopbackSetLag((rest != NULL) ? atoi(rest) : 0);
        portNetHost("Loopback");
    }
    else netLog("unknown \"%s\" - try: net status", sub);
}
