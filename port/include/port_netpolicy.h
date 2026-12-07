/**
 * port_netpolicy.h - what the game does when someone leaves an online game.
 *
 * The netcode only reports what happened (port_net.h notices); this module
 * decides, and tells the players:
 *
 *   a guest left / dropped     everyone remaining is told. A host left with
 *                              no guests ends the match normally (results,
 *                              then back to the room, alone).
 *   the host left / dropped    every guest is told, leaves the match at once
 *                              and returns to the main menu.
 *   someone left the match     (LEAVE MATCH: portNetEndMatch) it ends for
 *                              everyone; all go back to MULTIPLAYER > ONLINE,
 *                              the room and its seats kept.
 *
 * Nobody waits on a player who is gone: the lockstep stops waiting the
 * moment the lobby says they left (net_lockstep.c).
 */
#ifndef PORT_NETPOLICY_H
#define PORT_NETPOLICY_H

#include <ultra64.h>

/** Every menu frame (front.c). */
void portNetPolicyMenuTick(void);

/** Every tick of a stage being played (boss.c). */
void portNetPolicyStageTick(void);

/** boss.c, while a match tick waits for a player's input. */
void portNetPolicyStallTick(void);

#endif /* PORT_NETPOLICY_H */
