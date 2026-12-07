/**
 * port_netpolicy.c - leaving an online game (see port_netpolicy.h).
 */
#include <stdio.h>
#include <stdlib.h>
#include <ultra64.h>
#include <bondtypes.h>
#include <bondconstants.h>
#include "boss.h"
#include "game/front.h"
#include "game/mpmenu.h"
#include "port_net.h"
#include "port_netpolicy.h"
#include "port_mpentry.h"
#include "port_overlay.h"

extern void portConPrintf(s32 showmsg, const char *fmt, ...);   /* port_console.c: on screen */
extern void portConLogf(const char *fmt, ...);                  /* port_console.c: the log */

static struct
{
    s32 backToMainMenu;   /* the room is gone: the menus return to the main menu */
    s32 inMatch;          /* a match was played: the menus after it go back to the room */
} s;

/* The message itself: on screen (the console's line, drawn over every screen,
 * menus and matches - one place to change for a dedicated banner) and in the
 * log, so a leave or a drop always leaves a trace. */
static void tellPlayers(const char *fmt, const char *what)
{
    char line[160];

    snprintf(line, sizeof(line), fmt, what);
    portConPrintf(1, "%s", line);
    portConLogf("ge: net: %s", line);
}

static const char *nameOf(const PortNetNotice *n)
{
    return (n->name[0] != '\0') ? n->name : "A player";
}

/* ---- in the menus ------------------------------------------------------------------ */

void portNetPolicyMenuTick(void)
{
    PortNetNotice n;

    while (portNetPollNotice(&n))
    {
        if (n.type == PORTNET_NOTICE_ROOM_CLOSED)
        {
            tellPlayers("The host left - the room is closed (%s)\n", n.text);
            s.backToMainMenu = 1;
        }
        else
        {   /* the host stays, alone or with whoever is left; the setup follows
             * the lobby's size by itself (port_mplobby.c) */
            tellPlayers("%s left the room\n", nameOf(&n));
        }
    }
#ifndef __EMSCRIPTEN__
    if (s.inMatch && !portNetMatchActive())
    {   /* the match is over (it ended, or someone left it): with the room still
         * open, back to MULTIPLAYER > ONLINE, the room and its seats as they were */
        s.inMatch = 0;
        if (portNetInLobby() && !s.backToMainMenu)
        {
            portConLogf("ge: net: match over - back to MULTIPLAYER > ONLINE\n");
            frontChangeMenu(MENU_MODE_SELECT, 0);
            portMpEntryOpen();
            portOverlaySetInternet(1);
            portOverlayOpen(PORT_OVERLAY_TAB_ONLINE, -1);
            return;
        }
    }
#endif
    if (s.backToMainMenu && current_menu != MENU_MODE_SELECT)
    {
        s.backToMainMenu = 0;
        frontChangeMenu(MENU_MODE_SELECT, 0);
    }
    else if (current_menu == MENU_MODE_SELECT)
    {
        s.backToMainMenu = 0;
    }
}

/* ---- in a match ---------------------------------------------------------------------- */

/* the host is alone: the match ends as if time ran out - results, then the room */
static void endMatchForLoneHost(void)
{
    if (g_gameOverFlag == 0)
    {
        mpCalculateAwards(FALSE);
    }
}

/* the host is gone: there is no match left to play - straight to the menus */
static void leaveMatchToMainMenu(void)
{
    s.backToMainMenu = 1;
    bossRunTitleStage();
}

/* someone (this machine too) left the match: it ends for everyone and the
 * room stays - the menus take everybody back to MULTIPLAYER > ONLINE (front.c) */
static s32 matchEnded(void)
{
    if (!portNetTakeMatchEnd())
    {
        return 0;
    }
    tellPlayers("%s\n", "The match was ended - back to the room");
    bossRunTitleStage();
    return 1;
}

/* boss.c, while a tick waits for a player's input: the one who left sends
 * none, so the end must be read here too */
void portNetPolicyStallTick(void)
{
    if (portNetMatchActive())
    {
        matchEnded();
    }
}

void portNetPolicyStageTick(void)
{
    PortNetNotice n;

    if (!portNetMatchActive() || matchEnded())
    {
        return;
    }
    s.inMatch = 1;
    {   /* tests: GE_NETENDAFTER=<ticks> leaves the match after that many ticks */
        static s32 after = -2, ticks;
        if (after == -2)
        {
            const char *e = getenv("GE_NETENDAFTER");
            after = (e != NULL) ? atoi(e) : -1;
        }
        if (after > 0 && ++ticks == after)
        {
            portNetEndMatch();
        }
    }
    while (portNetPollNotice(&n))
    {
        if (n.type == PORTNET_NOTICE_ROOM_CLOSED)
        {
            tellPlayers("The host left the match (%s)\n", n.text);
            leaveMatchToMainMenu();
            return;
        }
        tellPlayers("%s left the match\n", nameOf(&n));
        if (portNetIsHost() && portNetMemberCount() <= 1)
        {
            endMatchForLoneHost();
        }
        /* others remain: the match goes on, the player who left stands still */
    }
}
