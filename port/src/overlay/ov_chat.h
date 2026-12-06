/**
 * ov_chat.h - the in-game chat, as the old LAN games had it: the last lines in
 * the bottom-left corner over the game, each shown for a few seconds then
 * fading, and a "SAY:" line to type in.
 *
 * After the Metroid Dread co-op mod's chat (MetroidCoop mod/dread_coop.c,
 * chat_draw / coop_key, by the same author): T opens the line, Enter sends,
 * Esc leaves; lines show 3 s, fade over 3 s, and all of them show while typing;
 * names in their player's colour. Here the lines are the room's (port_net's
 * chat, the lobby's too), so they carry on from the lobby into the match.
 */
#ifndef OV_CHAT_H
#define OV_CHAT_H

#include "ov_bridge.h"

namespace ov {

/* main thread (T pressed, in a room): open the line to type in */
void chatOpen();
/* any thread: the line is open (it takes the keyboard, the game gets nothing) */
bool chatTyping();
/* render thread: something to draw (a recent line, or the line open) */
bool chatVisible(const OvSnapshot &s);
/* render thread, inside the frame: the lines, and the line being typed.
 * overlayOpen: the overlay has its own chat; only new lines are taken in. */
void chatDraw(const OvSnapshot &s, bool overlayOpen);

} /* namespace ov */

#endif
