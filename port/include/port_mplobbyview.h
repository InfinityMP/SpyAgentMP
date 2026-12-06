/**
 * port_mplobbyview.h - what an online lobby looks like on the multiplayer
 * setup screen (port_mplobbyview.c). The rules - who may change what, what
 * START does - stay in port_mplobby.h; this module only shows the lobby and
 * takes its chat.
 *
 *   roster      under the crest, on the setup page: every player and their
 *               HOST / READY / UNREADY state
 *   LOBBY page  the middle folder tab: the players with their connection,
 *               and the chat (A / Enter / click: the on-screen keyboard,
 *               port_osk.h). B, or the tab again, returns to the setup.
 */
#ifndef PORT_MPLOBBYVIEW_H
#define PORT_MPLOBBYVIEW_H

#include <ultra64.h>

/** Every menu frame: the page closes when the lobby or the screen goes. */
void portMpLobbyViewMenuTick(void);

/** The LOBBY page is up, in place of the setup rows. */
s32  portMpLobbyViewPageOpen(void);

/** The middle tab: the LOBBY page, or back to the setup. */
void portMpLobbyViewTogglePage(void);
void portMpLobbyViewClosePage(void);

/** Open the LOBBY page as soon as the setup screen is in a lobby (GE_MENU=xroom). */
void portMpLobbyViewOpenPageInLobby(void);

/** The middle tab's label for the page now showing. */
const char *portMpLobbyViewTabLabel(void);

/** LOBBY page, every frame it is up. 1 = the chat's keyboard is up and owns
 *  the input this frame (the setup screen takes none). */
s32  portMpLobbyViewPageInterface(void);

/** LOBBY page: A pressed on it (not on a tab) - the keyboard, for a chat line. */
void portMpLobbyViewPageSelect(void);

Gfx *portMpLobbyViewDrawPage(Gfx *DL);
Gfx *portMpLobbyViewDrawRoster(Gfx *DL);

#endif /* PORT_MPLOBBYVIEW_H */
