/**
 * port_touch.c - on-screen touch controls (browser build, port/web/touch.js).
 *
 * The page draws the controls and owns every gesture; this file only takes
 * the result, once per frame, and hands it to the same places a controller's
 * input goes:
 *   - N64 buttons (Z fire, R aim, START, A/B and the D-pad in menus) and the
 *     Move stick are merged into player 1's pad right after its own merge
 *     (libultra_shim.c, portInputPadMerge(0)). A non-N64 player reads that
 *     stick as Move (analog walk + strafe, bondview2.c port drive block).
 *   - Port actions (reload, use, next weapon, crouch, watch paging ...) are
 *     pressed on pad 0 through portJoyPortPadDown, so they latch, expire and
 *     respect portBondControlsLive exactly like a bound key.
 *   - Look drags go to input_pc.c portInputTouchLook, a delta stream beside
 *     the mouse's that needs no pointer lock.
 * Online play samples the merged pad, the look deltas and the actions
 * (net_game.c), so touch input travels in the match frames with no net code.
 *
 * Contract with touch.js (keep in step with TOUCH_ACTS there):
 *   portTouchSet(buttons, acts, x, y) - N64 button bits, bit i = sTouchActNames[i],
 *                                       Move stick in N64 units (y up)
 *   portTouchLook(dx, dy)             - look motion, mouse counts (y down)
 *   portTouchState()                  - TOUCHST_* bits below
 *   portTouchEnd()                    - controls hidden: release everything
 *   portTouchDefaults()               - once per browser: the touch defaults
 *                                       (Auto-Aim on), applied on the next poll
 *
 * TOUCH PLAYER: env GE_TOUCH=1 (touch.js sets it before main on a touch
 * device) or any touch input marks player 1 as a touch player, who gets
 * Auto-Aim like a pad (input_pc.c seeds it on, video.c portMouseBlocksAutoAim
 * does not block it) - aiming with a thumb has no mouse precision.
 */
#include <ultra64.h>
#include <stdlib.h>
#include <string.h>

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#define TOUCH_EXPORT EMSCRIPTEN_KEEPALIVE
#else
#define TOUCH_EXPORT
#endif

extern s32 portJoyPortBindCount(void);
extern const char *portJoyPortBindName(s32 i);
extern void portJoyPortPadDown(s32 pad, s32 act);
extern void portInputTouchLook(s32 dx, s32 dy);
extern s32 portStageRunning(void);
extern s32 portGameplayHasPointer(void);
extern s32 portKbmPlayerMenuOpen(void);
extern s32 portKbmPlayerHudState(void);
extern s32 portOptFind(const char *key);
extern s32 portOptSetValue(s32 i, s32 v);
extern void portConLogf(const char *fmt, ...);

/* touch.js action bit i presses the Port action of this name */
static const char *const sTouchActNames[] = {
    "reload",         /* 0 */
    "use",            /* 1 */
    "prev_weapon",    /* 2 */
    "next_weapon",    /* 3 */
    "crouch_toggle",  /* 4 */
    "watch_prev",     /* 5 */
    "watch_next",     /* 6 */
    "watch_up",       /* 7 */
    "watch_down",     /* 8 */
    "next_inventory", /* 9 */
};
#define TOUCH_ACT_COUNT ((s32) (sizeof(sTouchActNames) / sizeof(sTouchActNames[0])))

/* portTouchState bits */
#define TOUCHST_STAGE    0x01 /* a stage is running (else: the front-end menus) */
#define TOUCHST_LIVE     0x02 /* gameplay owns the controls (move, look, fire) */
#define TOUCHST_WATCH    0x04 /* solo pause: the watch is up */
#define TOUCHST_MPMENU   0x08 /* multiplayer: this player's in-match menu is up */
#define TOUCHST_AIMING   0x10
#define TOUCHST_CROUCHED 0x20
#define TOUCHST_DEAD     0x40

static u16 sButtons;
static u32 sActs;
static s8  sStickX, sStickY;
static s32 sActIdx[TOUCH_ACT_COUNT];
static s32 sResolved;
static s32 sTouchUsed;       /* any touch input this run */
static s32 sDefaultsPending; /* portTouchDefaults asked; applied in portTouchMerge */

/** A touch player drives player 1: input_pc.c / video.c give it Auto-Aim like a pad. */
s32 portTouchIsPlayer(void)
{
    static s32 env = -1;

    if (env < 0)
    {
        const char *e = getenv("GE_TOUCH");
        env = (e != NULL && e[0] == '1');
    }
    return env || sTouchUsed;
}

static void touchResolve(void)
{
    s32 i, j;

    for (i = 0; i < TOUCH_ACT_COUNT; i++)
    {
        sActIdx[i] = -1;
        for (j = 0; j < portJoyPortBindCount(); j++)
        {
            const char *n = portJoyPortBindName(j);
            if (n != NULL && strcmp(n, sTouchActNames[i]) == 0)
            {
                sActIdx[i] = j;
                break;
            }
        }
    }
    sResolved = 1;
}

static s8 touchClampAxis(s32 v)
{
    return (s8) (v > 85 ? 85 : (v < -85 ? -85 : v));
}

TOUCH_EXPORT void portTouchSet(u32 buttons, u32 acts, s32 x, s32 y)
{
    sButtons = (u16) buttons;
    sActs = acts;
    sStickX = touchClampAxis(x);
    sStickY = touchClampAxis(y);
    if (buttons != 0 || acts != 0 || x != 0 || y != 0)
    {
        sTouchUsed = 1;
    }
}

TOUCH_EXPORT void portTouchDefaults(void)
{
    sDefaultsPending = 1;
}

TOUCH_EXPORT void portTouchLook(s32 dx, s32 dy)
{
    portInputTouchLook(dx, dy);
}

TOUCH_EXPORT void portTouchEnd(void)
{
    portTouchSet(0, 0, 0, 0);
}

TOUCH_EXPORT s32 portTouchState(void)
{
    s32 st = 0;

    if (!portStageRunning())
    {
        return 0;
    }
    st |= TOUCHST_STAGE;
    if (portGameplayHasPointer())
    {
        st |= TOUCHST_LIVE;
    }
    if (portKbmPlayerMenuOpen())
    {
        st |= TOUCHST_MPMENU;
    }
    return st | portKbmPlayerHudState(); /* WATCH / AIMING / CROUCHED / DEAD */
}

/** libultra_shim.c, right after player 1's own merge: OR the touch buttons in,
 *  and a deflected touch stick wins over a centred one. */
void portTouchMerge(OSContPad *pad)
{
    s32 i;

    if (sDefaultsPending)
    {   /* here, not in portTouchDefaults: the merge runs after this poll's
         * portInputPollTick, so player 1's device record (which seeds a
         * keyboard player's auto_aim off) is already settled and stays put */
        sDefaultsPending = 0;
        i = portOptFind("auto_aim");
        if (i >= 0 && portOptSetValue(i, 1))
        {
            portConLogf("ge: touch: touch defaults applied (Auto-Aim on)\n");
        }
    }
    if (sButtons == 0 && sActs == 0 && sStickX == 0 && sStickY == 0)
    {
        return;
    }
    pad->button |= sButtons;
    if (sStickX != 0 || sStickY != 0)
    {
        pad->stick_x = sStickX;
        pad->stick_y = sStickY;
    }
    if (sActs != 0)
    {
        if (!sResolved)
        {
            touchResolve();
        }
        for (i = 0; i < TOUCH_ACT_COUNT; i++)
        {
            if ((sActs & (1u << i)) && sActIdx[i] >= 0)
            {
                portJoyPortPadDown(0, sActIdx[i]);
            }
        }
    }
}
