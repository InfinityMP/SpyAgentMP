/**
 * port_netpolicy.c - leaving an online game (see port_netpolicy.h).
 */
#include <stdio.h>
#include <ultra64.h>
#include <bondtypes.h>
#include <bondconstants.h>
#include "boss.h"
#include "game/front.h"
#include "game/mpmenu.h"
#include "port_net.h"
#include "port_netpolicy.h"

extern void portConPrintf(s32 showmsg, const char *fmt, ...);   /* port_console.c: on screen */
extern void portConLogf(const char *fmt, ...);                  /* port_console.c: the log */

static struct
{
    s32 backToMainMenu;   /* the room is gone: the menus return to the main menu */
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

void portNetPolicyStageTick(void)
{
    PortNetNotice n;

    if (!portNetMatchActive())
    {
        return;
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
