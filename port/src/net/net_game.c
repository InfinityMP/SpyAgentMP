/**
 * net_game.c - the netcode's only dependency on GoldenEye (see net_game.h).
 *
 * The netcode drives the game the way the attract-mode demos do
 * (ramromreplay.c): a playback function feeds every controller sample, the
 * RNGs start from a known seed, and the simulation steps one field per tick
 * (frametiming.c). On top of the N64 pad, the port's own inputs are carried in
 * the frame and read per player (input_pc.c, bondview2.c, joy_port.c).
 */
#include <string.h>
#include "net_game.h"
#include "bondtypes.h"
#include "game/bondview.h"   /* struct player: prop->pos for the fingerprint */
#include "joy.h"             /* struct contsample, joySetPlaybackFunc */

/* ---- game and port symbols this adapter uses ----------------------------------- */
extern u64 g_randomSeed, g_tlbRandomSeed, g_chrObjRandomSeed;
extern s32 lastFrameCounter, currentFrameCounter, previousFrameCounter, halfFrameCounter,
           isFrameCounterOdd, halfMinusPreviousCounter;
extern s32 selected_stage;
extern struct player *g_playerPointers[4];
extern s32 get_selected_num_players(void);
extern void joySetContDataIndex(s32 index);
extern s32 portNetMatchCapture(u8 *out, s32 cap);           /* front.c */
extern void portJoyLocalTickPad(OSContPad *out);            /* joy.c */
extern void portInputLocalDigitalMove(s32 *dx, s32 *dy);    /* input_pc.c */
extern void portInputMouseLookDelta(f32 *dx, f32 *dy);
extern void portInputMouseLookDeltaDeg(f32 *dxdeg, f32 *dydeg);
extern s32 portInputMouseDirectMode(void);
extern f32 portInputMouseAimScale(void);
extern void portJoyPortNetBegin(s32 on);                    /* joy_port.c */
extern void portJoyPortNetSampleLocal(s32 player, u32 *held, u32 *pressed, u16 *opts);
extern void portJoyPortNetSet(s32 pad, u32 held, u32 pressed, u16 opts);

#define CONTDATA_PLAYBACK 1   /* joy.c: the controller data the game reads during playback */
#define CONTDATA_REGULAR  0

/* ---- match lifecycle ------------------------------------------------------------ */

s32 netGameCaptureMatch(u8 *out, s32 cap)
{
    return portNetMatchCapture(out, cap);
}

s32 netGameMatchPlayers(void)
{
    return get_selected_num_players();
}

s32 netGameMatchStage(void)
{
    return selected_stage;
}

void netGameSeed(u64 seed)
{
    g_randomSeed = seed;
    g_tlbRandomSeed = seed ^ 0x9E3779B97F4A7C15ull;
    g_chrObjRandomSeed = seed ^ 0xD1B54A32D192ED03ull;
    /* the menus ran a different number of frames on every machine */
    lastFrameCounter = -1;
    currentFrameCounter = 0;
    previousFrameCounter = -1;
    halfFrameCounter = 0;
    isFrameCounterOdd = 0;
    halfMinusPreviousCounter = 0;
}

void netGameInstallPlayback(NetGamePlaybackFn fn, s32 players)
{
    joySetPlaybackFunc((contplaybackfunc) fn, players);
    joySetContDataIndex(CONTDATA_PLAYBACK);
}

void netGameRemovePlayback(void)
{
    joySetPlaybackFunc(NULL, -1);
    joySetContDataIndex(CONTDATA_REGULAR);
}

void netGameActionsNetMode(s32 on)
{
    portJoyPortNetBegin(on);
}

/* ---- per tick ----------------------------------------------------------------------- */

void netGameSampleLocalInput(s32 localPlayer, NetFrame *out)
{
    netFrameNeutral(out);
    (void) localPlayer;
#ifdef GE_VIDEO
    {
        OSContPad pad;
        s32 dx = 0, dy = 0;

        portJoyLocalTickPad(&pad);
        portInputLocalDigitalMove(&dx, &dy);
        out->buttons = pad.button;
        out->stickX = pad.stick_x;
        out->stickY = pad.stick_y;
        out->moveX = (s8) ((dx < 0) ? -1 : (dx > 0) ? 1 : 0);
        out->moveY = (s8) ((dy < 0) ? -1 : (dy > 0) ? 1 : 0);
        portInputMouseLookDelta(&out->lookX, &out->lookY);
        out->mouseDirect = portInputMouseDirectMode() != 0;
        if (out->mouseDirect)
        {
            portInputMouseLookDeltaDeg(&out->yaw, &out->pitch);
        }
        out->aimScale = portInputMouseAimScale();
        portJoyPortNetSampleLocal(localPlayer, &out->actionsHeld, &out->actionsPressed, &out->actionOptions);
    }
#endif
}

void netGameApplyFrame(void *samples, s32 index, s32 player, const NetFrame *f)
{
    OSContPad *pad = &((struct contsample *) samples)[index].pads[player];

    pad->button = f->buttons;
    pad->stick_x = f->stickX;
    pad->stick_y = f->stickY;
    pad->errno = 0;
    portJoyPortNetSet(player, f->actionsHeld, f->actionsPressed, f->actionOptions);
}

void netGameClearPad(void *samples, s32 index, s32 slot)
{
    OSContPad *pad = &((struct contsample *) samples)[index].pads[slot];
    memset(pad, 0, sizeof(*pad));
}

s32 netGameSampleRingSize(void)
{
    return CONTSAMPLE_LEN;
}

/* FNV-1a over the main RNG and every player's position: any divergence in
 * the simulation shows up here within a few ticks */
u32 netGameFingerprint(s32 players)
{
    u32 h = 2166136261u;
    const u8 *b = (const u8 *) &g_randomSeed;
    s32 i, k;

    for (k = 0; k < (s32) sizeof(g_randomSeed); k++)
    {
        h = (h ^ b[k]) * 16777619u;
    }
    for (i = 0; i < players && i < 4; i++)
    {
        const struct player *pl = g_playerPointers[i];
        if (pl != NULL && pl->prop != NULL)
        {
            const u8 *q = (const u8 *) &pl->prop->pos;
            for (k = 0; k < (s32) sizeof(pl->prop->pos); k++)
            {
                h = (h ^ q[k]) * 16777619u;
            }
        }
    }
    return h;
}
