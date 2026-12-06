/**
 * port_viewlayout.h - how the screen is divided between the players' views,
 * kept apart from how many players the game has.
 *
 * The game derives both from getPlayerCount(). They differ in an online
 * match: the simulation has every player, but each machine shows only its
 * own player, full screen. Layout code (viewport getters, split dividers,
 * HUD placement) asks this module; gameplay code keeps getPlayerCount().
 *
 * Determinism: the layout must be identical on every machine of a match,
 * because view sizes reach the simulation (aspect, screen-space auto-aim).
 * portViewLayoutPlayers() therefore depends only on match state, never on
 * which machine runs it; only portViewShowsPlayer() differs per machine, and
 * it may only decide what gets DRAWN.
 */
#ifndef PORT_VIEWLAYOUT_H
#define PORT_VIEWLAYOUT_H

#include <ultra64.h>

/** 1 while each machine shows a single, full-screen view (an online match). */
s32 portViewSolo(void);

/** The player count the screen layout is built for: 1 in solo view. */
s32 portViewLayoutPlayers(void);

/** Is `playernum`'s view drawn on this machine's screen? */
s32 portViewShowsPlayer(s32 playernum);

#ifdef TARGET_N64
#define VIEW_LAYOUT_PLAYERS() getPlayerCount()
#else
#define VIEW_LAYOUT_PLAYERS() portViewLayoutPlayers()
#endif

#endif /* PORT_VIEWLAYOUT_H */
