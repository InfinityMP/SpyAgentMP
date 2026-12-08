/**
 * net_game.c - the netcode's only dependency on GoldenEye (see net_game.h).
 *
 * The netcode drives the game the way the attract-mode demos do
 * (ramromreplay.c): a playback function feeds every controller sample, the
 * RNGs start from a known seed, and the simulation steps one field per tick
 * (frametiming.c). On top of the N64 pad, the port's own inputs are carried in
 * the frame and read per player (input_pc.c, bondview2.c, joy_port.c).
 */
#include <stdio.h>
#include <string.h>
#include "net_game.h"
#include "bondtypes.h"
#include "game/bondview.h"   /* struct player: prop->pos for the fingerprint */
#include "joy.h"             /* struct contsample, joySetPlaybackFunc */
#include "game/player.h"     /* g_playerPlayerData: the status line's tally */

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
extern void portNetLockClear(void);                         /* video.c */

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
    if (!on)
    {
        portNetLockClear();   /* the match's screen shape and FOVs end with it */
    }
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

static u32 fnv(u32 h, const void *p, s32 n)
{
    const u8 *b = (const u8 *) p;
    s32 k;

    for (k = 0; k < n; k++)
    {
        h = (h ^ b[k]) * 16777619u;
    }
    return h;
}

#define FNV0 2166136261u

/* FNV-1a over the main RNG and, per player, what a divergence touches first:
 * any split in the simulation shows up here within a few ticks, and the part
 * that differs says where to look */
s32 netGameFingerprintParts(s32 players, u32 *parts)
{
    s32 i, n = 0;

    parts[n++] = fnv(FNV0, &g_randomSeed, sizeof(g_randomSeed));
    for (i = 0; i < players && i < 4; i++)
    {
        const struct player *pl = g_playerPointers[i];
        u32 pos = FNV0, view = FNV0, life = FNV0, aim = FNV0, arms = FNV0;

        if (pl != NULL)
        {
            if (pl->prop != NULL)
            {
                pos = fnv(pos, &pl->prop->pos, sizeof(pl->prop->pos));
            }
            view = fnv(view, &pl->vv_theta, sizeof(pl->vv_theta));
            view = fnv(view, &pl->vv_verta, sizeof(pl->vv_verta));
            life = fnv(life, &pl->bondhealth, sizeof(pl->bondhealth));
            life = fnv(life, &pl->bondarmour, sizeof(pl->bondarmour));
            aim = fnv(aim, &pl->crosshair_angle, sizeof(pl->crosshair_angle));
            arms = fnv(arms, &pl->hands[0].weaponnum, sizeof(pl->hands[0].weaponnum));
            arms = fnv(arms, &pl->hands[1].weaponnum, sizeof(pl->hands[1].weaponnum));
            arms = fnv(arms, pl->ammoheldarr, sizeof(pl->ammoheldarr));
        }
        parts[n++] = pos;
        parts[n++] = view;
        parts[n++] = life;
        parts[n++] = aim;
        parts[n++] = arms;
    }
    return n;
}

/* the 10 s status line (net_match.c): each player's health and tally, to
 * see in a test log that the match had fights in it */
void netGameDescribe(s32 players, char *out, s32 cap)
{
    s32 i, len = 0;

    out[0] = '\0';
    for (i = 0; i < players && i < 4 && len < cap - 1; i++)
    {
        const struct player *pl = g_playerPointers[i];
        len += snprintf(out + len, cap - len, "%sP%d hp %.2f kills %d shots %d at %.0f,%.0f,%.0f", (i > 0) ? ", " : "",
                        (int) i + 1, (pl != NULL) ? (double) pl->bondhealth : 0.0, g_playerPlayerData[i].kill_count,
                        g_playerPlayerData[i].shot_count[0] + g_playerPlayerData[i].shot_count[1],
                        (pl != NULL && pl->prop != NULL) ? (double) pl->prop->pos.f[0] : 0.0,
                        (pl != NULL && pl->prop != NULL) ? (double) pl->prop->pos.f[1] : 0.0,
                        (pl != NULL && pl->prop != NULL) ? (double) pl->prop->pos.f[2] : 0.0);
    }
}

/* the status line's feel check (net_match.c): where this machine's own
 * player faces and stands as the tick starts - what the last frame showed */
s32 netGameLocalView(s32 player, f32 *theta, f32 *x, f32 *z)
{
    const struct player *pl = (player >= 0 && player < 4) ? g_playerPointers[player] : NULL;

    if (pl == NULL || pl->prop == NULL)
    {
        return 0;
    }
    *theta = pl->vv_theta;
    *x = pl->prop->pos.f[0];
    *z = pl->prop->pos.f[2];
    return 1;
}

const char *netGamePartName(s32 part)
{
    static const char *const kNames[NET_GAME_PLAYER_PARTS] = { "position", "view", "health", "crosshair", "weapons" };
    static char buf[32];

    if (part == 0)
    {
        return "rng";
    }
    part--;
    snprintf(buf, sizeof(buf), "P%d %s", (int) (part / NET_GAME_PLAYER_PARTS) + 1, kNames[part % NET_GAME_PLAYER_PARTS]);
    return buf;
}

u32 netGameFingerprint(s32 players)
{
    u32 parts[NET_GAME_MAX_PARTS];
    const s32 n = netGameFingerprintParts(players, parts);

    return fnv(FNV0, parts, n * (s32) sizeof(u32));
}
