/**
 * port_netpolicy.c - leaving an online game (see port_netpolicy.h).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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
extern void videoRepresentLast(void);                           /* video.c: the last frame again */

/* where the menus go once the match's stage is gone */
enum
{
    AFTER_NOTHING = 0,
    AFTER_ROOM,          /* the room is still there: MULTIPLAYER > ONLINE, its roster */
    AFTER_NO_ROOM        /* the room is gone: MULTIPLAYER > ONLINE, the room search */
};

static struct
{
    s32 after;           /* AFTER_*: what the next menu frame does */
    s32 inMatch;         /* a match was played: whatever ends it, the menus take over */
    s32 banner;          /* the "waiting for" banner is up */
} s;

/* The message itself: on screen (the console's line, drawn over every screen,
 * menus and matches) and in the log, so a leave or a drop always leaves a trace. */
static void tellPlayers(const char *fmt, const char *what)
{
    char line[160];

    snprintf(line, sizeof(line), fmt, what);
    portConPrintf(1, "%s", line);
    portConLogf("ge: net: %s", line);
}

/* a notice in the corner, the same words in the log */
static void toast(const char *text)
{
    portConLogf("ge: net: %s\n", text);
#ifndef __EMSCRIPTEN__
    portOverlayToast("", text, PORT_OVERLAY_TOP_RIGHT, 5.0f);
#else
    portConPrintf(1, "%s\n", text);
#endif
}

static const char *nameOf(const PortNetNotice *n)
{
    return (n->name[0] != '\0') ? n->name : "A player";
}

/* the room is gone (the host closed it, or the link to it died - from here the
 * two look the same when the host's own connection is the one that failed) */
static void roomGone(const PortNetNotice *n)
{
    if (strstr(n->text, "closed") != NULL)
    {
        toast("The host closed the server");
    }
    else if (strstr(n->text, "lost") != NULL)
    {
        toast("Connection to the host lost");   /* theirs or ours: the same from here */
    }
    else
    {
        char line[160];
        snprintf(line, sizeof(line), "Server closed (%s)", n->text);
        toast(line);
    }
    s.after = AFTER_NO_ROOM;
}

/* ---- in the menus ------------------------------------------------------------------ */

void portNetPolicyMenuTick(void)
{
    PortNetNotice n;
    s32 after;

    while (portNetPollNotice(&n))
    {
        if (n.type == PORTNET_NOTICE_ROOM_CLOSED)
        {
            roomGone(&n);
        }
        else
        {   /* the host stays, alone or with whoever is left; the setup follows
             * the lobby's size by itself (port_mplobby.c) */
            tellPlayers("%s left the room\n", nameOf(&n));
        }
    }
    if (s.inMatch && !portNetMatchActive())
    {   /* the match is over, however it ended */
        s.inMatch = 0;
        if (s.after == AFTER_NOTHING)
        {
            s.after = portNetInLobby() ? AFTER_ROOM : AFTER_NO_ROOM;
        }
    }
    after = s.after;
    s.after = AFTER_NOTHING;
    if (after == AFTER_NOTHING)
    {
        return;
    }
#ifndef __EMSCRIPTEN__
    /* MULTIPLAYER > ONLINE: the room as it was (the host starts the next match
     * with whoever is left), or with no room the search for one */
    portConLogf("ge: net: back to MULTIPLAYER > ONLINE (%s)\n", (after == AFTER_ROOM) ? "the room" : "no room");
    frontChangeMenu(MENU_MODE_SELECT, 0);
    portMpEntryOpen();
    portOverlaySetInternet(1);
    portOverlayOpen(PORT_OVERLAY_TAB_ONLINE, (after == AFTER_ROOM) ? -1 : PORT_OVERLAY_PAGE_FIND);
#else
    if (after == AFTER_NO_ROOM && current_menu != MENU_MODE_SELECT)
    {
        frontChangeMenu(MENU_MODE_SELECT, 0);
    }
#endif
}

/* ---- in a match ---------------------------------------------------------------------- */

/* the match is over for this machine: its stage goes, the menus take over */
static void leaveMatch(s32 after)
{
    if (s.after == AFTER_NOTHING || after == AFTER_NO_ROOM)
    {
        s.after = after;
    }
    if (s.banner)
    {
        s.banner = 0;
        portOverlaySetBanner(NULL);
    }
    bossRunTitleStage();
}

/* someone (this machine too) left the match, or dropped: it ends for everyone
 * and the room stays */
static s32 matchEnded(void)
{
    if (!portNetTakeMatchEnd())
    {
        return 0;
    }
    tellPlayers("%s\n", "The match is over - back to the room");
    leaveMatch(AFTER_ROOM);
    return 1;
}

/* who has left or dropped: any of it ends the match for everyone */
static s32 readNotices(void)
{
    PortNetNotice n;

    while (portNetPollNotice(&n))
    {
        if (n.type == PORTNET_NOTICE_ROOM_CLOSED)
        {
            roomGone(&n);
            leaveMatch(AFTER_NO_ROOM);
            return 1;
        }
        {
            char line[160];
            snprintf(line, sizeof(line), "%s left the match - back to the room", nameOf(&n));
            toast(line);
        }
        portNetEndMatch();   /* everyone hears it, whoever saw the drop first */
        (void) portNetTakeMatchEnd();
        leaveMatch(AFTER_ROOM);
        return 1;
    }
    if (!portNetInLobby())
    {   /* this machine left the room itself (LEAVE / CLOSE ROOM mid-match) */
        leaveMatch(AFTER_NO_ROOM);
        return 1;
    }
    return 0;
}

/* boss.c, while a tick waits for a player's input. The screen keeps showing
 * the last frame with a banner naming who is late, and the match ends here
 * too: a player who left sends no input, so no tick would run to see it. */
void portNetPolicyStallTick(void)
{
    s32 slot, ms;

    if (!portNetMatchActive())
    {
        return;
    }
    if (matchEnded() || readNotices())
    {
        return;
    }
    if (portNetWaitingFor(&slot, &ms) && ms >= 250)
    {
        static s32 lastShown = -1, lastFrame = -100;
        const s32 secs = ms / 1000;
        if (!s.banner || secs != lastShown)
        {
            PortNetMemberInfo mi;
            char line[96];
            const char *who = (portNetMemberInSlot(slot, &mi) && mi.name[0] != '\0') ? mi.name : "a player";
            snprintf(line, sizeof(line), "WAITING FOR %s... %d S", who, (int) secs + 1);
            portOverlaySetBanner(line);
            s.banner = 1;
            lastShown = secs;
        }
        if (ms - lastFrame >= 16 || ms < lastFrame)
        {   /* the frozen frame again, now with the banner over it (~60 a second) */
            lastFrame = ms;
            videoRepresentLast();
        }
    }
}

void portNetPolicyStageTick(void)
{
    if (!portNetMatchActive())
    {
        return;
    }
    if (s.banner)
    {   /* the late player's input came: play on */
        s.banner = 0;
        portOverlaySetBanner(NULL);
    }
    if (matchEnded() || readNotices())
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
}
