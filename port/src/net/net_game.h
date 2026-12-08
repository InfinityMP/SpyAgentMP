/**
 * net_game.h - the one adapter between the netcode and the game.
 *
 * Every netcode module above is game-agnostic; whatever must touch GoldenEye's
 * globals, its controller path or the port's input layer goes through these
 * functions (net_game.c). Porting the netcode to another game means rewriting
 * this file, nothing else.
 */
#ifndef NET_GAME_H
#define NET_GAME_H

#include <ultra64.h>
#include "net_frame.h"

/** The per-tick controller hook the lockstep installs (joy.c playback). */
typedef s32 (*NetGamePlaybackFn)(void *samples, s32 lastSample);

/* ---- match lifecycle ------------------------------------------------------ */

/** Host: pack everything a client needs to start the same match (front.c). */
s32  netGameCaptureMatch(u8 *out, s32 cap);

/** Number of players and the stage the start chose. */
s32  netGameMatchPlayers(void);
s32  netGameMatchStage(void);

/** Put every RNG and frame counter in the same state on every machine. */
void netGameSeed(u64 seed);

/** Route every controller read through `fn` (players pads), or back to local. */
void netGameInstallPlayback(NetGamePlaybackFn fn, s32 players);
void netGameRemovePlayback(void);

/** Switch the port-action layer (joy_port.c) to per-player frame data. */
void netGameActionsNetMode(s32 on);

/* ---- per tick ---------------------------------------------------------------- */

/** This machine's input for the frame it is about to send: its own devices,
 *  and the per-player options of localPlayer (the slot it plays). */
void netGameSampleLocalInput(s32 localPlayer, NetFrame *out);

/** Write player `player`'s frame into controller sample `samples`/`index`, and
 *  hand its port actions to joy_port.c. */
void netGameApplyFrame(void *samples, s32 index, s32 player, const NetFrame *f);

/** Clear the controller slots past the last player in sample `index`. */
void netGameClearPad(void *samples, s32 index, s32 slot);

s32  netGameSampleRingSize(void);

/** Fingerprint of the simulation state, compared between machines. */
u32  netGameFingerprint(s32 players);

/** The fingerprint in parts, so a mismatch says WHAT diverged: part 0 is the
 *  RNG, then NET_GAME_PLAYER_PARTS per player (position, view, health and
 *  armour, crosshair, weapons and ammo). Returns the part count. */
#define NET_GAME_PLAYER_PARTS 5
#define NET_GAME_MAX_PARTS    (1 + 4 * NET_GAME_PLAYER_PARTS)
s32  netGameFingerprintParts(s32 players, u32 *parts);
const char *netGamePartName(s32 part);

/** "P1 hp 0.75 kills 2 shots 40, P2 ..." for the match status line. */
void netGameDescribe(s32 players, char *out, s32 cap);
/* this machine's player as the tick starts (facing in degrees, x / z); 0 = none */
s32 netGameLocalView(s32 player, f32 *theta, f32 *x, f32 *z);

#endif /* NET_GAME_H */
