/**
 * net_match.h - starting and running an online match.
 *
 * The host packs the match (net_game.c / front.c) with a fresh seed and sends
 * it to everyone (NET_MSG_MATCH_START); every machine - the host too - takes
 * that start from the menus (front.c via netMatchTakeStart) and enters the
 * stage the same way. At that stage's load the RNGs are seeded and the
 * lockstep begins; at its unload everything returns to local play.
 */
#ifndef NET_MATCH_H
#define NET_MATCH_H

#include <ultra64.h>
#include "net_codec.h"

#define NET_MATCH_START_MAX 4096   /* packed match settings */

void netMatchHostStart(void);

/** The menus, every frame: the pending start to enter (length), or 0. */
s32  netMatchTakeStart(u8 *buf, s32 cap);

void netMatchStageBegin(s32 stage);
void netMatchStageEnd(void);
s32  netMatchActive(void);

/** NET_MSG_MATCH_START */
void netMatchOnMessage(s32 fromPeer, NetReader *r);

/* someone leaves the match: it ends for everyone, the room stays (NET_MSG_MATCH_END) */
void netMatchRequestEnd(void);
s32  netMatchTakeEnd(void);   /* 1 once: this match was ended, leave its stage */
void netMatchOnEnd(s32 fromPeer, NetReader *r);

#endif /* NET_MATCH_H */
