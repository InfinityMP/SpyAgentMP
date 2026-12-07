/**
 * ov_model.c - the overlay's GAME / PLAYER / SETTINGS side, on the sim thread
 * (ov_bridge.h): front.c's menu tick (portOverlayMenuTick) runs the UI's
 * changes there, between frames - never from the network pump, which can run
 * in the middle of game code - and refreshes the rows the UI draws.
 *
 *   GAME      front.c's setup rows (port_mpoverlay.h); the host changes them
 *             online (the lobby republishes), guests read them
 *   PLAYER    the character, and the player's own quick options
 *   SETTINGS  the port's option table (port_options.c), sorted into pages
 *   photos    the character portraits, decoded once from the player's ROM
 */
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ultra64.h>
#include <bondconstants.h>
#include "game/image.h"
#include "port_net.h"
#include "port_overlay.h"
#include "port_mpentry.h"
#include "ov_bridge.h"

/* SDL's header fights ultra64.h here: the one call this file needs */
extern unsigned int SDL_GetTicks(void);

/* port_options.c / port_option_help.c (they have no header) */
s32 portOptFind(const char *key);
const char *portOptLabel(s32 i);
s32 portOptAvailable(s32 i);
s32 portOptValueCount(s32 i);
const char *portOptValueTextAt(s32 i, s32 idx);
s32 portOptValueIndex(s32 i);
const char *portOptValueText(s32 i);
s32 portOptSetIndex(s32 i, s32 idx);
void portOptStep(s32 i, s32 dir);
s32 portOptGet(s32 i);
const char *portOptHelp(const char *key);
s32 portClassicOwns(const char *key);
void portClassicSetLive(s32 on);
void portConLogf(const char *fmt, ...);
/* port_wsets.c, mp_weapon.c */
s32 portWsetCount(void);
const char *portWsetName(s32 i);
const char *portWsetCurrent(void);
void portWsetSetCurrent(const char *name);
s32 portWsetCleanName(const char *in, char *out, s32 n);
s32 portWsetLoad(const char *name, s32 items[8]);
s32 portWsetSave(const char *name, const s32 items[8]);
s32 portWsetDelete(const char *name);
void portWsetRescan(void);
s32 portMpWeaponCatalogCount(void);
s32 portMpWeaponCatalogItem(s32 k);
void portMpWeaponSetItems(s32 set, s32 items[8]);
void portMpWeaponCustomApply(const s32 items[8]);
s32 portMpWeaponIsCustom(void);
s32 getMPWeaponSet(void);
/* port_watchpages.c: the bind API (device, row), shared by every screen that binds */
s32 portBindCount(s32 dev);
const char *portBindLabel(s32 dev, s32 i);
const char *portBindValueText(s32 dev, s32 i);
s32 portBindModeIsN64(s32 dev);
s32 portBindModeCanN64(s32 dev);
void portBindModeToggle(s32 dev);
s32 portBindCaptureActive(void);
s32 portBindCapturingRow(s32 i);
s32 portBindCaptureBegin(s32 dev, s32 i);
s32 portBindCaptureTick(void);
void portBindCaptureCancel(void);
s32 portBindUnbind(s32 dev, s32 i);
void portBindResetDefaults(s32 dev);
/* video.c: the resolution list */
s32 portVideoResCount(void);
s32 portVideoResGet(s32 i, s32 *w, s32 *h);
s32 portVideoResCurrent(void);
s32 portVideoResLocked(void);
s32 portVideoResApply(s32 i);
/* port_mpsettings.c: the saved match settings */
s32 portMpSetCount(void);
const char *portMpSetName(s32 i);
const char *portMpSetCurrent(void);
s32 portMpSetDelete(const char *name);
/* port_profiles.c: a seat's name and control settings */
s32 portProfileCount(void);
const char *portProfileName(s32 i);
const char *portProfileActive(s32 player);
s32 portProfileSeatOf(const char *name);
s32 portProfileLoad(s32 player, s32 i);
s32 portProfileSave(s32 player, const char *name);
void portProfileClear(s32 player);
s32 portProfileDelete(s32 player, const char *name);
void portProfileRescan(void);
/* input_pc.c: the devices, and a pad's layouts */
s32 portInputDeviceCount(void);
const char *portInputDeviceLabel(s32 dev);
s32 portInputDeviceSlot(s32 dev);
s32 portInputDeviceIsRaphnet(s32 dev);
s32 portInputLayoutCount(void);
const char *portInputLayoutName(s32 i);
s32 portInputLayoutIsUser(s32 i);
s32 portInputLayoutFitsSlot(s32 slot, s32 i);
s32 portInputLayoutInUse(s32 dev);
s32 portInputLayoutApply(s32 dev, s32 i);
s32 portInputLayoutSaveCurrent(s32 dev, const char *name);
s32 portInputLayoutDelete(s32 i);

/* front.c exports the weapons' names for the editor (portMpOvWeaponName);
 * until it does, the catalogue shows item numbers */
#ifndef OV_WEAPON_NAMES
#define OV_WEAPON_NAMES 1
#endif

const char *const ovSetCategory[OV_SET_CATS] = { "DISPLAY", "GRAPHICS", "AUDIO", "CONTROLS", "GAMEPLAY", "HUD", "UPDATES" };

/* the SETTINGS pages: the folder's sheets, regrouped (keys a build lacks are skipped) */
static const struct { int cat; const char *key; } sSetRows[] = {
    { 0, "fullscreen" }, { 0, "widescreen" }, { 0, "vsync" }, { 0, "maxfps" }, { 0, "hfov_wide" },
    { 0, "weapon_fov" }, { 0, "low_res" },
    { 1, "filtering" }, { 1, "anisotropy" }, { 1, "msaa" }, { 1, "mipmaps" }, { 1, "filter_2d" }, { 1, "high_lod" },
    /* Classic Mode, and what it applies (the CLASSIC sheet's rows) */
    { 1, "n64_aa" }, { 1, "classic_res" }, { 1, "classic_filter" }, { 1, "classic_aniso" }, { 1, "classic_pacing" },
    { 1, "classic_msaa" }, { 1, "classic_mipmaps" }, { 1, "classic_filter2d" }, { 1, "classic_pillars" },
    { 1, "classic_hitches" }, { 1, "classic_n64aa" }, { 1, "classic_composite" },
    { 2, "music_volume" }, { 2, "sfx_volume" }, { 2, "stereo_pan" }, { 2, "mute_unfocused" },
    { 3, "overlay_pad" }, { 3, "mouse" }, { 3, "smart_mouse_lock" }, { 3, "p1_hybrid" }, { 3, "mouse_sens_x" }, { 3, "mouse_sens_y" },
    { 3, "mouse_sens_aim" }, { 3, "deadzone" }, { 3, "deadzone_look" }, { 3, "trigger_threshold" },
    { 3, "stick_scale" }, { 3, "rumble" }, { 3, "detonate_use_reload" }, { 3, "shoot_next_prev" },
    { 3, "no_aim_crouch" }, { 3, "background_input" },
    { 4, "aim_lock" }, { 4, "scope_steady" }, { 4, "head_roll" }, { 4, "fix_shootthrough" },
    { 4, "distance_fading" }, { 4, "true_enemy_rockets" }, { 4, "unlimited_explosions" }, { 4, "fast_pause" },
    { 4, "mouse_auto_aim" }, { 4, "random_blood" }, { 4, "unlock_all" }, { 4, "setting_help" },
    { 5, "always_crosshair" }, { 5, "mission_timer" }, { 5, "pause_pillars" }, { 5, "hud_wide" },
    { 5, "health_wide" }, { 5, "hud_scale" }, { 5, "show_fps" }, { 5, "armor_hud" }, { 5, "watch_static" },
    { 6, "update_alpha" },   /* UPDATES: the rest of the page is overlay_ui.cpp's updatesPanel */
};

/* the PLAYER tab's quick options: how this player aims and looks */
static const char *const sQuickRows[] = {
    "auto_aim", "aim_control", "look_updown", "look_ahead", "sight_on_screen", "ammo_on_screen",
};

#define OV_MODEL_CMDS 32

static OvCmd sCmds[OV_MODEL_CMDS];   /* queued by the network pump, run by the menu tick (sim thread both) */
static int sCmdCount;
static OvModel sModel;               /* under the bridge lock */
static OvModel sBuild;               /* sim thread scratch */
static int sDirty = 1;
static int sWantPhotos;              /* under the bridge lock */
static int sPhotosReady;             /* under the bridge lock */
static OvPhoto sPhotos[OV_PRINTS];
static s32 sWset[8];                 /* the custom set being edited */
static int sWsetLoaded;
static s32 sBindDev;                 /* SETTINGS > BUTTONS: the device being edited */
static s32 sProfSeat;                /* PLAYER > PROFILE: the seat shown offline */
/* a mode picked in exclusive fullscreen goes back by itself unless kept: the
 * monitor may not show it, and then nobody can read the row to undo it */
#define OV_RES_REVERT_MS 12000
static s32 sResPrev = -1;            /* the mode to go back to; -1 = nothing pending */
static u32 sResSince;

static int mySlot(void);

/* the seat PLAYER > PROFILE works on: online, this machine's player */
static int profSeat(void)
{
    return portNetInLobby() ? mySlot() : (int) sProfSeat;
}

/* "Mouse and Keyboard\n" -> the text without the menu font's newline */
static void lineCopy(char *dst, size_t cap, const char *src)
{
    snprintf(dst, cap, "%s", src != NULL ? src : "");
    dst[strcspn(dst, "\n")] = '\0';
}

static void buildBinds(OvModel *m)
{
    int k;

    m->devCount = portInputDeviceCount() < OV_DEVICES_MAX ? portInputDeviceCount() : OV_DEVICES_MAX;
    if (sBindDev >= m->devCount)
    {
        sBindDev = 0;   /* that pad went away */
    }
    m->bindDev = sBindDev;
    for (k = 0; k < m->devCount; k++)
    {
        lineCopy(m->devNames[k], sizeof(m->devNames[k]), portInputDeviceLabel(k));
    }
    m->bindCanMode = portBindModeCanN64(sBindDev) && !portInputDeviceIsRaphnet(sBindDev);
    m->bindN64 = portBindModeIsN64(sBindDev);
    m->bindCount = portBindCount(sBindDev) < OV_BINDS_MAX ? portBindCount(sBindDev) : OV_BINDS_MAX;
    m->bindCapRow = -1;
    for (k = 0; k < m->bindCount; k++)
    {
        lineCopy(m->binds[k].label, sizeof(m->binds[k].label), portBindLabel(sBindDev, k));
        lineCopy(m->binds[k].value, sizeof(m->binds[k].value), portBindValueText(sBindDev, k));
        if (portBindCapturingRow(k))
        {
            m->bindCapRow = k;
        }
    }
    m->layoutCount = 0;
    m->layoutInUse = -1;
    if (sBindDev > 0)
    {
        const s32 slot = portInputDeviceSlot(sBindDev);
        const int n = portInputLayoutCount() < OV_LAYOUTS_MAX ? portInputLayoutCount() : OV_LAYOUTS_MAX;
        for (k = 0; k < n; k++)
        {
            lineCopy(m->layouts[k].name, sizeof(m->layouts[k].name), portInputLayoutName(k));
            m->layouts[k].user = portInputLayoutIsUser(k);
            m->layouts[k].fits = portInputLayoutFitsSlot(slot, k);
        }
        m->layoutCount = n;
        m->layoutInUse = portInputLayoutInUse(sBindDev);
    }
}

void ovModelQueue(const OvCmd *cmd)
{
    if (sCmdCount < OV_MODEL_CMDS)
    {
        sCmds[sCmdCount++] = *cmd;
    }
}

/* ---- rows --------------------------------------------------------------------------------- */

static void optRow(PortMpOvRow *r, const char *key, int cat, char *help, size_t helpCap)
{
    const s32 o = portOptFind(key);
    const int n = portOptValueCount(o);
    int k, cur;

    memset(r, 0, sizeof(*r));
    snprintf(r->key, sizeof(r->key), "%s", key);
    snprintf(r->label, sizeof(r->label), "%s%s", strncmp(key, "classic_", 8) == 0 ? "Classic: " : "", portOptLabel(o));
    r->label[strcspn(r->label, "\n")] = '\0';
    snprintf(r->value, sizeof(r->value), "%s", portOptValueText(o));
    r->value[strcspn(r->value, "\n")] = '\0';
    r->section = cat;
    r->cur = -1;
    /* Classic Mode decides these while it is on */
    r->locked = strcmp(key, "n64_aa") != 0 && portClassicOwns(key) && portOptGet(portOptFind("n64_aa")) != 0;
    if (n > PORT_MPOV_CHOICES)
    {
        r->count = -1;   /* a stepper */
    }
    else
    {
        cur = portOptValueIndex(o);
        for (k = 0; k < n; k++)
        {
            r->values[k] = k;
            snprintf(r->choice[k], sizeof(r->choice[k]), "%s", portOptValueTextAt(o, k));
            r->choice[k][strcspn(r->choice[k], "\n")] = '\0';
        }
        r->count = n;
        r->cur = cur;
    }
    if (help != NULL)
    {
        const char *h = portOptHelp(key);
        snprintf(help, helpCap, "%s", h != NULL ? h : "");
    }
}

static int mySlot(void)
{
    int i;

    if (portNetInLobby())
    {
        for (i = 0; i < 4; i++)
        {
            PortNetMemberInfo mi;
            if (portNetMemberInSlot(i, &mi) && mi.isYou)
            {
                return i;
            }
        }
    }
    return 0;
}

static void build(int inStage, int inFrontMenus)
{
    OvModel *m = &sBuild;
    const int online = portNetInLobby();
    size_t i;

    memset(m, 0, sizeof(*m));

    m->gameCount = portMpOvDescribe(m->game, PORT_MPOV_ROWS, online);
    m->canAbort = inStage;
    m->onlineMatch = inStage && portNetMatchActive();   /* LEAVE MATCH: it ends for all, the room stays */
    if (portNetMatchActive() || inStage)
    {
        snprintf(m->gameWhy, sizeof(m->gameWhy), "%s", "A MISSION IS UNDER WAY");
    }
    else if (online && !portNetIsHost())
    {
        snprintf(m->gameWhy, sizeof(m->gameWhy), "%s", "THE HOST SETS THE MATCH");
    }
    else
    {
        m->gameEditable = 1;
    }

    {   /* DISPLAY: the window's resolution (the display's own in borderless fullscreen) */
        PortMpOvRow *r = &m->set[m->setCount];
        const int n = portVideoResCount(), cur = portVideoResCurrent();
        int from = cur - PORT_MPOV_CHOICES / 2, k;
        if (from > n - PORT_MPOV_CHOICES) from = n - PORT_MPOV_CHOICES;
        if (from < 0) from = 0;
        memset(r, 0, sizeof(*r));
        snprintf(r->key, sizeof(r->key), "%s", "resolution");
        snprintf(r->label, sizeof(r->label), "%s", "Resolution");
        r->cur = -1;
        for (k = from; k < n && r->count < PORT_MPOV_CHOICES; k++)
        {
            s32 w = 0, h = 0;
            portVideoResGet(k, &w, &h);
            r->values[r->count] = k;
            snprintf(r->choice[r->count], sizeof(r->choice[0]), "%dx%d", (int) w, (int) h);
            if (k == cur) r->cur = r->count;
            r->count++;
        }
        snprintf(r->value, sizeof(r->value), "%s", r->cur >= 0 ? r->choice[r->cur] : "Custom");
        r->section = 0;
        r->locked = portVideoResLocked() || n == 0;
        snprintf(m->help[m->setCount], OV_HELP_MAX, "%s", portVideoResLocked()
                 ? "Borderless fullscreen shows the display's own resolution. Pick Windowed or Exclusive to choose one."
                 : "The window's size, or the display mode in exclusive fullscreen.");
        m->setCount++;
    }
    for (i = 0; i < sizeof(sSetRows) / sizeof(sSetRows[0]) && m->setCount < OV_SET_ROWS; i++)
    {
        const s32 o = portOptFind(sSetRows[i].key);
        if (o >= 0 && portOptAvailable(o))
        {
            optRow(&m->set[m->setCount], sSetRows[i].key, sSetRows[i].cat, m->help[m->setCount], OV_HELP_MAX);
            m->setCount++;
        }
    }
    {   /* GAMEPLAY: the port's cheats, after the options (a mission takes them as it starts) */
        const int locked = inStage || online;
        int k;
        for (k = 0; k < portMpOvCheatCount() && m->setCount < OV_SET_ROWS; k++)
        {
            PortMpOvRow *r = &m->set[m->setCount];
            const int on = portMpOvCheatOn(k);
            memset(r, 0, sizeof(*r));
            snprintf(r->key, sizeof(r->key), "cheat%d", k);
            snprintf(r->label, sizeof(r->label), "Cheat: %s", portMpOvCheatName(k));
            snprintf(r->choice[0], sizeof(r->choice[0]), "%s", "Off");
            snprintf(r->choice[1], sizeof(r->choice[1]), "%s", "On");
            r->values[0] = 0;
            r->values[1] = 1;
            r->count = 2;
            r->cur = on;
            snprintf(r->value, sizeof(r->value), "%s", r->choice[on]);
            r->section = 4;
            r->locked = locked;
            snprintf(m->help[m->setCount], OV_HELP_MAX, "%s",
                     locked ? "Set outside a mission and outside an online room, as on Rare's cheat screen."
                            : "Takes effect when the next mission starts. A mission played with a cheat on is not recorded.");
            m->setCount++;
        }
    }
    for (i = 0; i < sizeof(sQuickRows) / sizeof(sQuickRows[0]) && m->quickCount < OV_QUICK_ROWS; i++)
    {
        const s32 o = portOptFind(sQuickRows[i]);
        if (o >= 0 && portOptAvailable(o))
        {
            optRow(&m->quick[m->quickCount++], sQuickRows[i], 0, NULL, 0);
        }
    }

    {   /* the custom weapon set */
        int k;
        if (!sWsetLoaded)
        {
            portMpWeaponSetItems(getMPWeaponSet(), sWset);
            sWsetLoaded = 1;
        }
        for (k = 0; k < 8; k++) m->wsetItems[k] = sWset[k];
        m->wsetCustom = portMpWeaponIsCustom();
        m->weaponCount = portMpWeaponCatalogCount() < OV_WEAPONS_MAX ? portMpWeaponCatalogCount() : OV_WEAPONS_MAX;
        for (k = 0; k < m->weaponCount; k++)
        {
            m->weapons[k].item = portMpWeaponCatalogItem(k);
#if OV_WEAPON_NAMES
            snprintf(m->weapons[k].name, sizeof(m->weapons[k].name), "%s", portMpOvWeaponName(m->weapons[k].item));
#else
            snprintf(m->weapons[k].name, sizeof(m->weapons[k].name), "Weapon %d", m->weapons[k].item);
#endif
        }
        m->savedCount = portWsetCount() < OV_SAVED_MAX ? portWsetCount() : OV_SAVED_MAX;
        for (k = 0; k < m->savedCount; k++) snprintf(m->saved[k], sizeof(m->saved[k]), "%s", portWsetName(k));
        snprintf(m->savedCurrent, sizeof(m->savedCurrent), "%s", portWsetCurrent() != NULL ? portWsetCurrent() : "");
    }

    buildBinds(m);
    m->resAsk = sResPrev >= 0;

    {   /* PLAYER > PROFILE */
        int k;
        m->profSeat = profSeat();
        m->profSeatFixed = online;
        snprintf(m->profActive, sizeof(m->profActive), "%s", portProfileActive(m->profSeat));
        m->profCount = portProfileCount() < OV_PROFILES_MAX ? portProfileCount() : OV_PROFILES_MAX;
        for (k = 0; k < m->profCount; k++)
        {
            snprintf(m->profiles[k].name, sizeof(m->profiles[k].name), "%s", portProfileName(k));
            m->profiles[k].seat = portProfileSeatOf(m->profiles[k].name);
        }
    }

    {   /* GAME > SAVED MATCHES */
        int k;
        m->matchCount = portMpSetCount() < OV_SAVED_MAX ? portMpSetCount() : OV_SAVED_MAX;
        for (k = 0; k < m->matchCount; k++) snprintf(m->matches[k], sizeof(m->matches[k]), "%s", portMpSetName(k));
        snprintf(m->matchCurrent, sizeof(m->matchCurrent), "%s", portMpSetCurrent());
    }

    m->slot = mySlot();
    m->playerChar = portMpOvPlayerChar(m->slot);
    m->localAvailable = portMpEntryLocalAvailable();
    m->frontMenus = inFrontMenus;
    m->charCount = portMpOvCharCount() < OV_CHARS_MAX ? portMpOvCharCount() : OV_CHARS_MAX;
    for (i = 0; i < (size_t) m->charCount; i++)
    {
        const int c = portMpOvCharAt((int) i);
        m->chars[i].c = c;
        m->chars[i].photo = portMpOvCharPhoto(c);
        snprintf(m->chars[i].name, sizeof(m->chars[i].name), "%s", portMpOvCharName(c));
    }
}

/* ---- commands ---------------------------------------------------------------------------------- */

static void run(const OvCmd *c, int inStage)
{
    switch (c->type)
    {
        case OV_CMD_GAMESET:
            if (inStage || portNetMatchActive() || (portNetInLobby() && !portNetIsHost()))
            {
                portConLogf("ge: overlay: %s refused (not this machine's to change now)\n", c->text);
                break;
            }
            portMpOvSet(c->text, c->arg);
            break;
        case OV_CMD_OPTSET:
        {
            const s32 o = portOptFind(c->text);
            if (strcmp(c->text, "resolution") == 0)
            {
                const s32 before = portVideoResCurrent();
                const s32 fs = portOptFind("fullscreen");
                if (portVideoResLocked() || !portVideoResApply(c->arg)) break;
                if (fs >= 0 && portOptGet(fs) == 2)
                {   /* exclusive: the first mode this run of picks came from */
                    if (sResPrev < 0) sResPrev = before;
                    sResSince = SDL_GetTicks();
                }
                break;
            }
            if (strncmp(c->text, "cheat", 5) == 0 && o < 0)
            {
                if (inStage || portNetInLobby())
                {
                    portConLogf("ge: overlay: %s refused (in a mission or an online room)\n", c->text);
                }
                else
                {
                    portMpOvCheatSet(atoi(c->text + 5), c->arg != 0);
                }
                break;
            }
            if (o < 0) break;
            if (strcmp(c->text, "n64_aa") == 0)
            {
                portClassicSetLive(c->arg != 0);   /* the preset too, as the VIDEO sheet does */
            }
            else
            {
                portOptSetIndex(o, c->arg);
            }
            break;
        }
        case OV_CMD_OPTSTEP:
        {
            const s32 o = portOptFind(c->text);
            if (o >= 0) portOptStep(o, c->arg < 0 ? -1 : 1);
            break;
        }
        case OV_CMD_WSET_EDIT:   /* arg 1: and use it now (CUSTOM picked on the Weapons row) */
            portMpWeaponSetItems(getMPWeaponSet(), sWset);   /* from the set in force */
            sWsetLoaded = 1;
            if (c->arg && !inStage && !portNetMatchActive() && !(portNetInLobby() && !portNetIsHost()))
            {
                portMpWeaponCustomApply(sWset);
            }
            break;
        case OV_CMD_WSET_SLOT:
        case OV_CMD_WSET_LOAD:
            if (inStage || portNetMatchActive() || (portNetInLobby() && !portNetIsHost()))
            {
                break;   /* the match's, as the GAME rows */
            }
            if (c->type == OV_CMD_WSET_SLOT)
            {
                const int slot = c->arg / 1000;
                if (slot >= 0 && slot < 8) sWset[slot] = c->arg % 1000;
            }
            else if (!portWsetLoad(c->text, sWset))
            {
                break;
            }
            else
            {
                portWsetSetCurrent(c->text);
            }
            portMpWeaponCustomApply(sWset);   /* the match uses it at once, as the game's editor did */
            break;
        case OV_CMD_WSET_SAVE:
        {
            char clean[32];
            if (portWsetCleanName(c->text, clean, (s32) sizeof(clean)) && portWsetSave(clean, sWset))
            {
                portWsetSetCurrent(clean);
                portWsetRescan();
            }
            break;
        }
        case OV_CMD_WSET_DELETE:
            portWsetDelete(c->text);
            portWsetRescan();
            break;
        case OV_CMD_MATCH_LOAD:
            if (inStage || portNetMatchActive() || (portNetInLobby() && !portNetIsHost()))
            {
                portConLogf("ge: overlay: loading %s refused (not this machine's to change now)\n", c->text);
                break;
            }
            if (!portMpOvMatchLoad(c->text))
            {
                portConLogf("ge: overlay: cannot load match settings %s\n", c->text);
            }
            else
            {   /* the custom weapon set came with it: the editor starts from the set in force */
                portMpWeaponSetItems(getMPWeaponSet(), sWset);
            }
            break;
        case OV_CMD_MATCH_SAVE:
            portMpOvMatchSave(c->text);
            break;
        case OV_CMD_MATCH_DELETE:
            portMpSetDelete(c->text);
            break;
        case OV_CMD_PROF_SEAT:
            if (c->arg >= 0 && c->arg < 4) sProfSeat = c->arg;
            break;
        case OV_CMD_PROF_LOAD:
        {
            int k;
            if (inStage)
            {
                portConLogf("ge: overlay: profile %s refused in a mission\n", c->text);
                break;
            }
            for (k = 0; k < portProfileCount(); k++)
            {
                if (strcmp(portProfileName(k), c->text) == 0)
                {
                    portProfileLoad(profSeat(), k);
                    break;
                }
            }
            break;
        }
        case OV_CMD_PROF_SAVE:
            portProfileSave(profSeat(), c->text);
            break;
        case OV_CMD_PROF_CLEAR:
            portProfileClear(profSeat());
            break;
        case OV_CMD_PROF_DELETE:
            portProfileDelete(profSeat(), c->text);
            break;
        case OV_CMD_RES_KEEP:
            if (sResPrev >= 0 && !c->arg) portVideoResApply(sResPrev);
            sResPrev = -1;
            break;
        case OV_CMD_ABORT:
            if (inStage && portNetMatchActive())
            {   /* online: the match ends for everyone, all go back to the room */
                portNetEndMatch();
                portOverlayClose();
            }
            else if (inStage)
            {
                extern void portWatchAbortMission(void);   /* options.c */
                portWatchAbortMission();
                portOverlayClose();
            }
            break;
        case OV_CMD_BIND_DEV:
            portBindCaptureCancel();
            if (c->arg >= 0 && c->arg < portInputDeviceCount()) sBindDev = c->arg;
            break;
        case OV_CMD_BIND_MODE:
            portBindCaptureCancel();
            portBindModeToggle(sBindDev);
            break;
        case OV_CMD_BIND_ARM:
            if (!portBindCaptureBegin(sBindDev, c->arg))
            {
                portConLogf("ge: overlay: row %d has nothing to bind on device %d\n", c->arg, (int) sBindDev);
            }
            break;
        case OV_CMD_BIND_CANCEL:
            portBindCaptureCancel();
            break;
        case OV_CMD_BIND_CLEAR:
            portBindCaptureCancel();
            portBindUnbind(sBindDev, c->arg);
            break;
        case OV_CMD_BIND_RESET:
            portBindResetDefaults(sBindDev);
            break;
        case OV_CMD_LAYOUT_APPLY:
            portBindCaptureCancel();
            portInputLayoutApply(sBindDev, c->arg);
            break;
        case OV_CMD_LAYOUT_SAVE:
            if (sBindDev > 0 && c->text[0] != '\0') portInputLayoutSaveCurrent(sBindDev, c->text);
            break;
        case OV_CMD_LAYOUT_DELETE:
            if (portInputLayoutIsUser(c->arg)) portInputLayoutDelete(c->arg);
            break;
        case OV_CMD_CHAR:
            if (!(inStage && portNetMatchActive()))
            {
                portMpOvSetPlayerChar(mySlot(), c->arg);   /* the lobby publishes this player's choice */
            }
            break;
        default:
            break;
    }
}

/* ---- portraits -------------------------------------------------------------------------------- */

/* each portrait's four tiles (UL, UR, LL, LR), by the game's MPCHRSELIMAGES order */
static const s16 sPhotoTiles[OV_PHOTOS][4] = {
    { IMAGE_BROSNAN_UL, IMAGE_BROSNAN_UR, IMAGE_BROSNAN_LL, IMAGE_BROSNAN_LR },
    { IMAGE_MOORE_UL, IMAGE_MOORE_UR, IMAGE_MOORE_LL, IMAGE_MOORE_LR },
    { IMAGE_DALTON_UL, IMAGE_DALTON_UR, IMAGE_DALTON_LL, IMAGE_DALTON_LR },
    { IMAGE_CONNERY_UL, IMAGE_CONNERY_UR, IMAGE_CONNERY_LL, IMAGE_CONNERY_LR },
    { IMAGE_BORIS_UL, IMAGE_BORIS_UR, IMAGE_BORIS_LL, IMAGE_BORIS_LR },
    { IMAGE_OURUMOV_UL, IMAGE_OURUMOV_UR, IMAGE_OURUMOV_LL, IMAGE_OURUMOV_LR },
    { IMAGE_TREVELYAN_UL, IMAGE_TREVELYAN_UR, IMAGE_TREVELYAN_LL, IMAGE_TREVELYAN_LR },
    { IMAGE_VALENTIN_UL, IMAGE_VALENTIN_UR, IMAGE_VALENTIN_LL, IMAGE_VALENTIN_LR },
    { IMAGE_XENIA_UL, IMAGE_XENIA_UR, IMAGE_XENIA_LL, IMAGE_XENIA_LR },
    { IMAGE_NATALYA_UL, IMAGE_NATALYA_UR, IMAGE_NATALYA_LL, IMAGE_NATALYA_LR },
    { IMAGE_BARON_UL, IMAGE_BARON_UR, IMAGE_BARON_LL, IMAGE_BARON_LR },
    { IMAGE_JAWS_UL, IMAGE_JAWS_UR, IMAGE_JAWS_LL, IMAGE_JAWS_LR },
    { IMAGE_MAYDAY_UL, IMAGE_MAYDAY_UR, IMAGE_MAYDAY_LL, IMAGE_MAYDAY_LR },
    { IMAGE_ODDJOB_UL, IMAGE_ODDJOB_UR, IMAGE_ODDJOB_LL, IMAGE_ODDJOB_LR },
    { IMAGE_RANDOM_UL, IMAGE_RANDOM_UR, IMAGE_RANDOM_LL, IMAGE_RANDOM_LR },
    { IMAGE_MISHKIN_UL, IMAGE_MISHKIN_UR, IMAGE_MISHKIN_LL, IMAGE_MISHKIN_LR },
};

/* one decoded tile into the picture at (ox, oy); I4 / I8 greyscale, the pool's
 * rows bottom-up (port_textures.c) */
static int putTile(const struct tex *t, unsigned char *dst, int dw, int dh, int ox, int oy)
{
    const int w = t->width, h = t->height;
    const int i4 = t->depth == 0;   /* G_IM_SIZ_4b */
    const int stride = i4 ? ((w + 15) & ~15) / 2 : (w + 7) & ~7;
    int x, y;

    if (t->gbiformat != 4 /* G_IM_FMT_I */ || t->depth > 1)
    {
        return 0;
    }
    for (y = 0; y < h; y++)
    {
        const unsigned char *row = t->data + (size_t) (h - 1 - y) * (size_t) stride;
        for (x = 0; x < w; x++)
        {
            const int px = ox + x, py = oy + y;
            int v;
            unsigned char *p;
            if (px >= dw || py >= dh) continue;
            v = i4 ? ((x & 1) ? (row[x >> 1] & 0x0F) : (row[x >> 1] >> 4)) * 17 : row[x];
            p = dst + ((size_t) py * (size_t) dw + (size_t) px) * 4;
            p[0] = p[1] = p[2] = (unsigned char) v;
            p[3] = 255;
        }
    }
    return 1;
}

static void decodePhotos(void)
{
    static u8 poolMem[96 * 1024];
    int ph, k, ok = 0;

    for (ph = 0; ph < OV_PHOTOS; ph++)
    {
        struct texpool pool;
        const struct tex *tiles[4];
        int tw = 0, th = 0, good = 1;

        texInitPool(&pool, poolMem, sizeof(poolMem));   /* a private pool: the stage's is left alone */
        for (k = 0; k < 4; k++)
        {
            texLoadFromTextureNum(sPhotoTiles[ph][k], &pool);
            tiles[k] = texFindInPool(sPhotoTiles[ph][k], &pool);
            good &= tiles[k] != NULL && tiles[k]->data != NULL;
        }
        if (!good)
        {
            continue;
        }
        tw = tiles[0]->width;
        th = tiles[0]->height;
        {   /* the tiles share a one-texel border: 2w-1 x 2h-1 */
            const int W = tw * 2 - 1, H = th * 2 - 1;
            unsigned char *rgba = (unsigned char *) calloc((size_t) W * (size_t) H, 4);
            if (rgba == NULL) continue;
            good = putTile(tiles[0], rgba, W, H, 0, 0) && putTile(tiles[1], rgba, W, H, tw - 1, 0)
                && putTile(tiles[2], rgba, W, H, 0, th - 1) && putTile(tiles[3], rgba, W, H, tw - 1, th - 1);
            if (!good)
            {
                free(rgba);
                continue;
            }
            ovBridgeLock();
            sPhotos[ph].w = W;
            sPhotos[ph].h = H;
            sPhotos[ph].rgba = rgba;
            ovBridgeUnlock();
            ok++;
        }
    }
    portConLogf("ge: overlay: %d character portraits from the ROM\n", ok);

    /* the arenas: Rare's stage select photo, one 68 x 44 greyscale texture each */
    ok = 0;
    for (ph = 0; ph < OV_ARENAS && ph < portMpOvArenaCount(); ph++)
    {
        struct texpool pool;
        const struct tex *t;
        const int num = portMpOvArenaTexture(ph);
        unsigned char *rgba;

        if (num < 0)
        {
            continue;
        }
        texInitPool(&pool, poolMem, sizeof(poolMem));
        texLoadFromTextureNum(num, &pool);
        t = texFindInPool(num, &pool);
        if (t == NULL || t->data == NULL)
        {
            continue;
        }
        rgba = (unsigned char *) calloc((size_t) t->width * (size_t) t->height, 4);
        if (rgba == NULL)
        {
            continue;
        }
        if (!putTile(t, rgba, t->width, t->height, 0, 0))
        {
            free(rgba);
            continue;
        }
        ovBridgeLock();
        sPhotos[OV_PHOTOS + ph].w = t->width;
        sPhotos[OV_PHOTOS + ph].h = t->height;
        sPhotos[OV_PHOTOS + ph].rgba = rgba;
        ovBridgeUnlock();
        ok++;
    }
    portConLogf("ge: overlay: %d arena photos from the ROM\n", ok);
}

/* ---- sim thread: front.c's menu tick ------------------------------------------------------- */

void portOverlayMenuTick(int inStage, int inFrontMenus)
{
    static int frames, wasOpen, lastStage, lastFront;
    const int open = portOverlayIsOpen();
    int i, n, want;

    n = sCmdCount;
    for (i = 0; i < n; i++)
    {
        run(&sCmds[i], inStage);
    }
    sCmdCount = 0;
    if (n > 0)
    {
        sDirty = 1;
    }

    ovBridgeLock();
    want = sWantPhotos && !sPhotosReady;
    ovBridgeUnlock();
    if (want && !inStage)
    {   /* outside a mission: the decoder shares the game's texture state */
        decodePhotos();
        ovBridgeLock();
        sPhotosReady = 1;
        ovBridgeUnlock();
    }

    if (sResPrev >= 0 && SDL_GetTicks() - sResSince >= OV_RES_REVERT_MS)
    {
        portConLogf("ge: overlay: resolution not kept - back to mode %d\n", (int) sResPrev);
        portVideoResApply(sResPrev);
        sResPrev = -1;
        sDirty = 1;
    }

    if (portBindCaptureActive())
    {   /* SETTINGS > BUTTONS waits for a press: the key / button capture reads the devices itself */
        if (!open)
        {
            portBindCaptureCancel();
        }
        else if (portBindCaptureTick())
        {
            sDirty = 1;   /* bound, cleared or given up: the rows show it */
        }
    }

    if (!open)
    {
        wasOpen = 0;
        return;
    }
    if (!wasOpen || inStage != lastStage || inFrontMenus != lastFront || ++frames >= 10)
    {
        sDirty = 1;   /* the lobby, the host, the menus may have changed it: look again */
    }
    wasOpen = 1;
    lastStage = inStage;
    lastFront = inFrontMenus;
    if (!sDirty)
    {
        return;
    }
    sDirty = 0;
    frames = 0;
    build(inStage, inFrontMenus);
    ovBridgeLock();
    if (memcmp(&sModel.game, &sBuild.game, sizeof(sBuild) - offsetof(OvModel, game)) != 0 || sModel.version == 0)
    {
        const int v = sModel.version + 1;
        sModel = sBuild;
        sModel.version = v;
    }
    ovBridgeUnlock();
}

/* ---- render thread ------------------------------------------------------------------------- */

int ovModelGet(OvModel *out, int *version)
{
    int changed = 0;

    ovBridgeLock();
    if (sModel.version != *version)
    {
        *out = sModel;
        *version = sModel.version;
        changed = 1;
    }
    ovBridgeUnlock();
    return changed;
}

int ovPhotosGet(const OvPhoto **photos)
{
    int ready;

    ovBridgeLock();
    sWantPhotos = 1;
    ready = sPhotosReady;
    ovBridgeUnlock();
    *photos = sPhotos;
    return ready;
}
