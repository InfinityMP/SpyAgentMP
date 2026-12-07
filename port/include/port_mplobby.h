/**
 * port_mplobby.h - the multiplayer setup screen's rules while in an online
 * lobby (port_mplobby.c). Offline, every answer here is "as the original".
 *
 *   - the lobby decides how many players there are, never the local pads;
 *   - the host owns the match settings, which every guest sees live;
 *   - a guest edits only their own Player Options; the rest is read-only;
 *   - START: the host starts once every guest is READY; a guest's START
 *     toggles their READY.
 */
#ifndef PORT_MPLOBBY_H
#define PORT_MPLOBBY_H

#include <ultra64.h>

/** The setup screen's rows, top to bottom. */
typedef enum PortMpSetupRow
{
    PORT_MPROW_PLAYERS = 0,
    PORT_MPROW_SCENARIO,
    PORT_MPROW_LEVEL,
    PORT_MPROW_LIMITS,
    PORT_MPROW_WEAPONS,
    PORT_MPROW_HEALTH,
    PORT_MPROW_PLAYER_OPTIONS,
    PORT_MPROW_GAMEPLAY,
    PORT_MPROW_SETTINGS
} PortMpSetupRow;

/** In an online lobby (the setup screen follows the rules above). */
s32  portMpLobbyActive(void);

/** Every menu frame: the host publishes its settings, guests apply the host's. */
void portMpLobbyMenuTick(void);

/** May this machine change `row`? */
s32  portMpLobbyRowEditable(PortMpSetupRow row);

/** START on the setup screen: 1 = start the match now (offline only). */
s32  portMpLobbyStartPressed(void);

/** What START does here, for its tab: "START" for the host (*enabled once
 *  everyone is READY), "READY" / "UNREADY" for a guest. NULL offline. */
const char *portMpLobbyStartLabel(s32 *enabled);

/** The player this machine sets up and plays online; -1 offline. */
s32  portMpLobbyLocalPlayer(void);

/** The local pad that drives `player`'s menus: the player's own pad offline;
 *  online, pad 0 for this machine's player and none (-1) for anyone else. */
s32  portMpLobbyPlayerPad(s32 player);

/** A member's published number ("fov" x100, "screen" width/height x1000), or
 *  this machine's own for its own slot; `fallback` when there is none. */
s32  portMpLobbyMemberInt(s32 slot, const char *key, s32 fallback);

/* front.c: the match settings as text, and back (Load / Save Settings' format) */
s32  portMpSettingsCapture(char *text, s32 cap);
void portMpSettingsApply(char *text);

#endif /* PORT_MPLOBBY_H */
