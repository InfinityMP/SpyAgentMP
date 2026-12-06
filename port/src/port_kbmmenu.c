/**
 * port_kbmmenu.c - the keyboard and mouse by context (see port_kbmmenu.h).
 */
#include "port_kbmmenu.h"

#define MENU_STICK 70   /* the arrows' push on the menu cursor: about the keyboard's WASD */

typedef enum KbmContext
{
    KBM_MENUS = 0,     /* the front end */
    KBM_MATCH_MENU,    /* a multiplayer match, with this player's menu up */
    KBM_MATCH_PLAY,    /* a multiplayer match, playing */
    KBM_SOLO_PLAY      /* a mission: Escape belongs to the watch */
} KbmContext;

static KbmContext currentContext(void)
{
    if (!portStageRunning())
    {
        return KBM_MENUS;
    }
    if (!portKbmPlayerInMatch())
    {
        return KBM_SOLO_PLAY;
    }
    return portKbmPlayerMenuOpen() ? KBM_MATCH_MENU : KBM_MATCH_PLAY;
}

static void acceptAndBack(OSContPad *pad, const PortKbmKeys *k)
{
    if (k->enter || k->mouseLeft)
    {
        pad->button |= A_BUTTON;
    }
    if (k->startOnlyFromEnter)
    {   /* in a menu Enter picks what is highlighted - it must not also be
         * START, which on the setup screen starts the match */
        pad->button &= (u16) ~START_BUTTON;
    }
}

static void arrowsToDpad(OSContPad *pad, const PortKbmKeys *k)
{
    if (k->up)    pad->button |= U_JPAD;
    if (k->down)  pad->button |= D_JPAD;
    if (k->left)  pad->button |= L_JPAD;
    if (k->right) pad->button |= R_JPAD;
}

/* the front end's crosshair cursor follows the stick */
static void arrowsToStick(OSContPad *pad, const PortKbmKeys *k)
{
    if (k->up || k->down)
    {
        pad->stick_y = (s8) (k->up ? MENU_STICK : -MENU_STICK);
    }
    if (k->left || k->right)
    {
        pad->stick_x = (s8) (k->left ? -MENU_STICK : MENU_STICK);
    }
}

void portKbmApplyContext(OSContPad *pad, const PortKbmKeys *k)
{
    /* Escape acts once per press: held, its START would open the match menu
     * and the next poll's B (the menu now up) would close it again */
    static u8 escapeWasDown;
    const s32 escapePress = k->escape && !escapeWasDown;

    escapeWasDown = k->escape;
    switch (currentContext())
    {
        case KBM_MENUS:
            /* Escape is already Back here (front.c, through the menu latch) */
            acceptAndBack(pad, k);
            arrowsToDpad(pad, k);
            arrowsToStick(pad, k);
            break;
        case KBM_MATCH_MENU:
            acceptAndBack(pad, k);
            arrowsToDpad(pad, k);
            if (escapePress)
            {
                pad->button |= B_BUTTON;   /* closes it; START there would confirm */
            }
            break;
        case KBM_MATCH_PLAY:
            if (escapePress)
            {
                pad->button |= START_BUTTON;   /* the match's pause menu */
            }
            break;
        default:
            break;
    }
}
