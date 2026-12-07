/**
 * port_netpolicy.h - what the game does when someone leaves an online game.
 *
 * The netcode only reports what happened (port_net.h notices); this module
 * decides, and tells the players:
 *
 *   anyone leaves or drops     the match ends for everyone (NET_MSG_MATCH_END
 *   mid-match (LEAVE MATCH,    from whoever saw it first); all go back to
 *   a lost link)               MULTIPLAYER > ONLINE, the room open with whoever
 *                              is left, and the host starts the next match.
 *   the room is gone (host     every guest is told ("The host closed the
 *   closed it, or the link     server" / "Connection to the host lost") and
 *   to it died)                lands on MULTIPLAYER > ONLINE's room search.
 *   a match ends normally      back to MULTIPLAYER > ONLINE, the room as it was.
 *
 * While a tick waits for a late player the last frame is drawn again with a
 * WAITING FOR <player> banner. A link silent for 6 s is dropped (the LAN
 * transport's timeout), which ends the match as above.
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
