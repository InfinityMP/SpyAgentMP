/**
 * port_kbmmenu.h - what the keyboard and mouse mean, by context.
 *
 * The N64 buttons the game reads differ from screen to screen (one menu
 * confirms with A, another with START, one steps with the D-pad, another with
 * the C buttons), and a keyboard player should not need to know that. This
 * layer gives the keyboard and mouse one meaning per context and turns it into
 * the buttons that context reads:
 *
 *                  Enter        Mouse Left   Escape        Arrow keys
 *   menus          accept (A)   accept (A)   back (B)      cursor + D-pad
 *   in-match menu  accept (A)   accept (A)   back (B)      D-pad
 *   match play     (as bound)   (as bound)   pause (START) (as bound)
 *
 * Applied where the keyboard becomes the controller state (video.c), so the
 * result is ordinary input: online it travels in the input frame like any
 * other press. Solo play keeps Escape on the watch (bondview2.c).
 */
#ifndef PORT_KBMMENU_H
#define PORT_KBMMENU_H

#include <ultra64.h>

/** This poll's relevant keys, already blank while typing or in the console. */
typedef struct PortKbmKeys
{
    u8 enter;
    u8 escape;
    u8 up, down, left, right;
    u8 mouseLeft;
    u8 startOnlyFromEnter;   /* START is held, and only because of Enter */
} PortKbmKeys;

/** Rewrite the keyboard player's pad for the context it is used in. */
void portKbmApplyContext(OSContPad *pad, const PortKbmKeys *keys);

/* the game's side of "which context" (bondview2.c / front.c) */
s32 portStageRunning(void);
s32 portKbmPlayerInMatch(void);     /* a multiplayer stage is being played */
s32 portKbmPlayerMenuOpen(void);    /* ...and the keyboard player's in-match menu is up */

#endif /* PORT_KBMMENU_H */
