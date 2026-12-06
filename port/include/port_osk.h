/**
 * port_osk.h - THE on-screen keyboard (port_osk.c): every name, address or
 * line of text the menus ask for is typed here.
 *
 * One at a time, centred on the screen and drawn over everything else.
 * However the player gets at it, it does the same:
 *
 *   pad        D-pad / C buttons / stick move, A presses the key, B cancels,
 *              START presses OK
 *   keyboard   typing types; the arrows move, Return presses the key that is
 *              lit, Backspace deletes, Escape cancels. A typed character
 *              lights OK, so typing and then Return is "done".
 *   mouse      points at a key and clicks it
 *
 * The caller opens it, ticks it once a frame until it reports an answer,
 * and reads the text. Drawing is the menus' (front.c, after every screen).
 */
#ifndef PORT_OSK_H
#define PORT_OSK_H

#include <ultra64.h>

#define PORT_OSK_TEXT_MAX 64   /* the longest text it holds, terminator included */

typedef enum PortOskResult
{
    PORT_OSK_RUNNING = 0,     /* still typing (or not open) */
    PORT_OSK_ACCEPTED,        /* OK: portOskText() holds the answer */
    PORT_OSK_CANCELLED        /* BACK / B / Escape */
} PortOskResult;

/** May `c` go into the text (NULL filter = printable ASCII)? */
typedef s32 (*PortOskCharFilter)(char c);

typedef struct PortOskRequest
{
    const char *title;          /* shown above the field, e.g. "SAVE SETTINGS AS" */
    const char *start;          /* the text it opens with; NULL = empty */
    s32 maxLen;                 /* characters; 0 = as many as fit PORT_OSK_TEXT_MAX */
    PortOskCharFilter allow;    /* what may be typed (the grid's keys too) */
    s32 pad;                    /* the controller that drives it: PLAYER_1, or a split-screen player's */
    s32 allowEmpty;             /* OK on nothing (or only spaces) is accepted */
} PortOskRequest;

void portOskOpen(const PortOskRequest *request);
void portOskClose(void);
s32  portOskIsOpen(void);

/** Once a frame while open. The answer is reported once, and the keyboard
 *  has closed by then. */
PortOskResult portOskTick(void);

/** The text typed so far (the answer, after PORT_OSK_ACCEPTED). */
const char *portOskText(void);

/** Over everything the screen drew (front.c's menu constructor). */
Gfx *portOskDraw(Gfx *DL);

#endif /* PORT_OSK_H */
