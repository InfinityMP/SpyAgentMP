/**
 * port_mpentry.h - the MULTIPLAYER entry pages of the mode select screen:
 *
 *   LOCAL  split screen on this machine (offline, as the original game)
 *   HOST   open a lobby others can join (LAN on desktop, online in a browser)
 *   JOIN   pick a lobby from the list, or type its address (desktop)
 *
 * The pages replace the mode select's rows while open, drawn and pointed at
 * the same way. front.c routes to them and acts on the result; the pages
 * talk to the netcode only through port_net.h.
 */
#ifndef PORT_MPENTRY_H
#define PORT_MPENTRY_H

#include <ultra64.h>

typedef enum PortMpEntryResult
{
    PORT_MPENTRY_STAY = 0,   /* still choosing */
    PORT_MPENTRY_BACK,       /* closed: back to the mode select rows */
    PORT_MPENTRY_LOCAL,      /* start offline split screen setup */
    PORT_MPENTRY_ONLINE      /* in a lobby (hosting or joined): go to the setup */
} PortMpEntryResult;

/** MULTIPLAYER was chosen: show the entry page. */
void portMpEntryOpen(void);
s32  portMpEntryIsOpen(void);
void portMpEntryClose(void);   /* the overlay took us into a lobby: front.c moves on */

/** Is the MULTIPLAYER row selectable? (HOST / JOIN need no second pad.) */
s32  portMpEntryAvailable(void);

/** Is LOCAL (split screen) possible: two or more controllers? */
s32  portMpEntryLocalAvailable(void);

/** Once per frame while open (mode select's interface): input and network. */
PortMpEntryResult portMpEntryInterface(void);

/** The open page's rows (mode select's constructor). */
Gfx *portMpEntryDraw(Gfx *DL);

#endif /* PORT_MPENTRY_H */
