/**
 * rollback.h - putting wrong guesses right (net_lockstep.c guesses late
 * frames; rollback.c restores the state from before the first guess and runs
 * the ticks again).
 *
 * After gsRestore puts the simulation back at the start of an earlier tick,
 * rbResimulate runs it forward, inside one frame, to where it was: each tick
 * takes its input from the lockstep's stored frames, builds a display list
 * that is thrown away, and steps the clock. The frame it is called in then
 * goes on with its own tick as usual.
 */
#ifndef ROLLBACK_H
#define ROLLBACK_H

#include <ultra64.h>

/** Run `ticks` whole ticks with nothing shown (boss.c portBossSimTick). Call
 *  only at the frame start hook, after a restore. */
void rbResimulate(s32 ticks);

/** Non-zero while rbResimulate runs: a tick that was already seen and heard
 *  once - it sends nothing, and its sounds are matched against the ones the
 *  first run started (rollback.c). */
s32 portRollbackResimulating(void);

/** Is p a sound handle (NULL or into snd.c's sound states)? The game keeps
 *  some in its state; what they point at is audio, not the simulation. */
s32 rbIsSoundHandle(const void *p);

#endif /* ROLLBACK_H */
