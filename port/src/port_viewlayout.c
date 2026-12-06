/**
 * port_viewlayout.c - view layout policy (see port_viewlayout.h).
 */
#include "port_viewlayout.h"
#include "port_net.h"

extern s32 getPlayerCount(void);   /* player.c */

s32 portViewSolo(void)
{
    return portNetMatchActive();
}

s32 portViewLayoutPlayers(void)
{
    return portViewSolo() ? 1 : getPlayerCount();
}

s32 portViewShowsPlayer(s32 playernum)
{
    return !portViewSolo() || playernum == portNetLocalSlot();
}
