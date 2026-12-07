/**
 * ov_bridge.h - between the overlay's UI (render thread) and the netcode
 * (sim thread). The UI never calls the netcode: it pushes commands, which the
 * sim thread runs in portOverlaySimTick, and reads a snapshot the sim thread
 * refreshes there. Both sides go through one mutex.
 */
#ifndef OV_BRIDGE_H
#define OV_BRIDGE_H

#ifdef __cplusplus
extern "C" {
#endif

#define OV_ROOMS_MAX  32
#define OV_CHAT_LINES 12
#define OV_TEXT_MAX   96

typedef struct OvRoom
{
    char id[48];
    char name[32];
    char host[24];
    int players, max;
    int online;          /* listed by Beholder (else found on the LAN) */
} OvRoom;

typedef struct OvMember
{
    int used;
    char name[24];
    int ready, isHost, isYou, link, rtt;
} OvMember;

typedef struct OvSnapshot
{
    int netState;        /* PORTNET_* */
    int inLobby, isHost, ready, allReady, memberCount, matchActive;
    char name[24];
    char lobbyName[32];
    char lobbyId[48];
    char status[OV_TEXT_MAX];
    int statusVersion;
    OvMember members[4];
    OvRoom rooms[OV_ROOMS_MAX];
    int roomCount;
    int listVersion;     /* changes when a room list arrives */
    int searching;       /* a list was asked for and has not come back */
    char chat[OV_CHAT_LINES][OV_TEXT_MAX];   /* newest first */
    int chatCount;
    int chatTotal;       /* every line so far: the HUD chat times new ones */
    int beholder;        /* online rooms available (beholder.dll loaded) */
    int publish;         /* HOST also lists the room online */
    int soloMission;     /* in a single-player mission: HOST / JOIN wait */
    int internet;        /* ONLINE / GAME / PLAYER shown (portOverlayInternet) */
} OvSnapshot;

enum OvCmdType
{
    OV_CMD_NAME = 1,     /* text */
    OV_CMD_HOST,         /* text = room name */
    OV_CMD_JOIN,         /* text = lobby id or address */
    OV_CMD_LIST,
    OV_CMD_LEAVE,
    OV_CMD_READY,        /* arg = 1 / 0 */
    OV_CMD_START,
    OV_CMD_SAY,          /* text */
    OV_CMD_PUBLISH,      /* arg = 1 / 0 */
    /* ov_model.c, run from front.c's menu tick: */
    OV_CMD_GAMESET,      /* text = the row's key, arg = one of its values */
    OV_CMD_OPTSET,       /* text = an option's key, arg = its value index */
    OV_CMD_OPTSTEP,      /* text = an option's key, arg = -1 / +1 */
    OV_CMD_CHAR,         /* arg = the character (mp_chr_setup index) */
    OV_CMD_LOCAL,        /* local split screen: the game's multiplayer setup */
    /* the custom weapon set (ov_model.c): the match uses it as soon as it changes */
    OV_CMD_WSET_EDIT,    /* start from the set in force (its eight weapons) */
    OV_CMD_WSET_SLOT,    /* arg = slot * 1000 + item */
    OV_CMD_WSET_LOAD,    /* text = a saved set's name */
    OV_CMD_WSET_SAVE,    /* text = the name to save it as */
    OV_CMD_WSET_DELETE,  /* text = a saved set's name */
    OV_CMD_QUIT,         /* leave the game */
    OV_CMD_UPDATE_RESTART, /* SETTINGS > UPDATES: a staged update is ready - close for GEMP-Updater.exe */
    OV_CMD_OPEN_URL,     /* text = an https:// address: the system's browser opens it */
    OV_CMD_INVITE_SEEN,  /* the Discord invite card was shown: gemp.ini remembers, it never shows by itself again */
    /* SETTINGS > BUTTONS (ov_model.c, port_watchpages.c's bind API) */
    OV_CMD_BIND_DEV,     /* arg = the device to edit (0 = mouse and keyboard) */
    OV_CMD_BIND_MODE,    /* a pad: port controls <-> the N64 control styles */
    OV_CMD_BIND_ARM,     /* arg = the row: the next key / button pressed binds it */
    OV_CMD_BIND_CANCEL,
    OV_CMD_BIND_CLEAR,   /* arg = the row: unbound */
    OV_CMD_BIND_RESET,   /* every row of the device back to its defaults */
    OV_CMD_LAYOUT_APPLY, /* arg = a layout's index */
    OV_CMD_LAYOUT_SAVE,  /* text = its name */
    OV_CMD_LAYOUT_DELETE, /* arg = a saved layout's index */
    /* GAME > SAVED MATCHES (Data/MatchSettings) */
    OV_CMD_MATCH_LOAD,   /* text = a saved match's name */
    OV_CMD_MATCH_SAVE,   /* text = the name to save the settings in force as */
    OV_CMD_MATCH_DELETE, /* text = a saved match's name */
    /* PLAYER > PROFILE (port_profiles.c): a seat's name and control settings */
    OV_CMD_PROF_SEAT,    /* arg = the seat (0-3) the section shows; offline only */
    OV_CMD_PROF_LOAD,    /* text = a profile's name */
    OV_CMD_PROF_SAVE,    /* text = the name to save the seat's settings as */
    OV_CMD_PROF_CLEAR,   /* the seat plays without one */
    OV_CMD_PROF_DELETE,  /* text = a profile's name */
    OV_CMD_RES_KEEP,     /* arg = 1: keep the resolution just picked; 0: go back */
    OV_CMD_ABORT         /* abort the mission (or the local match): back to the menus */
};

/* ---- the GAME / PLAYER / SETTINGS model (ov_model.c) ----------------------------------------- */

#include "port_mpoverlay.h"

#define OV_SET_ROWS   80
#define OV_SET_CATS   7
#define OV_QUICK_ROWS 8
#define OV_HELP_MAX   200
#define OV_CHARS_MAX  70
#define OV_PHOTOS     16
#define OV_ARENAS     24                      /* the arenas' prints follow the portraits */
#define OV_PRINTS     (OV_PHOTOS + OV_ARENAS)
#define OV_WEAPONS_MAX 48
#define OV_SAVED_MAX   50
#define OV_DEVICES_MAX 9
#define OV_BINDS_MAX   64
#define OV_LAYOUTS_MAX 40
#define OV_PROFILES_MAX 32

/* a settings row: count < 0 is a stepper (too many values for a list: left / right) */
typedef struct OvModel
{
    int version;                         /* changes whenever anything below does */
    int gameCount;
    PortMpOvRow game[PORT_MPOV_ROWS];
    int gameEditable;                    /* this machine may change the match now */
    char gameWhy[64];                    /* else why not */
    int setCount;
    PortMpOvRow set[OV_SET_ROWS];        /* .section = the category */
    char help[OV_SET_ROWS][OV_HELP_MAX];
    int quickCount;
    PortMpOvRow quick[OV_QUICK_ROWS];    /* the PLAYER tab's own options */
    int slot;                            /* this machine's player */
    int playerChar;                      /* in force for it (-1 = its default) */
    int localAvailable;                  /* split screen: enough controllers */
    int frontMenus;                      /* on the folder screens (LOCAL / HOST / JOIN go from there) */
    int charCount;
    struct { char name[32]; int c, photo; } chars[OV_CHARS_MAX];   /* the pickers' order */
    /* the custom weapon set: its eight slots, what can go in them, the saved sets */
    int wsetItems[8];
    int wsetCustom;                      /* the match uses the custom set */
    int weaponCount;
    struct { int item; char name[24]; } weapons[OV_WEAPONS_MAX];
    int savedCount;
    char saved[OV_SAVED_MAX][32];
    char savedCurrent[32];               /* the saved set last loaded or saved */
    /* SETTINGS > BUTTONS: one device's binds */
    int devCount, bindDev;               /* device 0 = mouse and keyboard, then each pad */
    char devNames[OV_DEVICES_MAX][48];
    int bindCanMode, bindN64;            /* a pad: which list it binds (port / N64 styles) */
    int bindCount;
    struct { char label[40]; char value[40]; } binds[OV_BINDS_MAX];
    int bindCapRow;                      /* the row waiting for a press, or -1 */
    int layoutCount;                     /* a pad's layouts (presets and saved) */
    struct { char name[40]; int user, fits; } layouts[OV_LAYOUTS_MAX];
    int layoutInUse;                     /* -1: none matches */
    /* GAME > SAVED MATCHES */
    int matchCount;
    char matches[OV_SAVED_MAX][24];
    char matchCurrent[24];               /* the one last loaded or saved */
    /* PLAYER > PROFILE */
    int profSeat;                        /* the seat shown: online, this machine's */
    int profSeatFixed;                   /* online: no other seat to pick */
    char profActive[24];                 /* the seat's profile, "" = none */
    int profCount;
    struct { char name[24]; int seat; } profiles[OV_PROFILES_MAX];   /* .seat: who has it, -1 = free */
    int resAsk;                          /* exclusive fullscreen changed mode: keep it? (goes back by itself) */
    int canAbort;                        /* in a mission or a match: ABORT MISSION / LEAVE MATCH */
    int onlineMatch;                     /* ... and it is an online match: LEAVE MATCH ends it for all */
} OvModel;

/* portraits, decoded once from the player's ROM (RGBA8, top row first) */
typedef struct OvPhoto
{
    int w, h;
    unsigned char *rgba;   /* NULL: not there (yet) */
} OvPhoto;

/* render thread: the model if it changed since *version (returns 1 and copies) */
int ovModelGet(OvModel *out, int *version);
/* render thread: ask for the prints; 1 once they are in (photos[OV_PRINTS]: the
 * portraits, then arena a at OV_PHOTOS + a) */
int ovPhotosGet(const OvPhoto **photos);
extern const char *const ovSetCategory[OV_SET_CATS];
/* ov_bridge.c -> ov_model.c: a command for the menu tick */
struct OvCmd;
void ovModelQueue(const struct OvCmd *cmd);

typedef struct OvCmd
{
    int type;
    int arg;
    char text[OV_TEXT_MAX];
} OvCmd;

void ovBridgePush(const OvCmd *cmd);    /* any thread */
void ovBridgeGet(OvSnapshot *out);      /* any thread */
void ovBridgeLock(void);                /* overlay.cpp: the bridge's mutex */
void ovBridgeUnlock(void);

/* overlay.cpp: open/close, for the bridge (overlay on = close after joining?) */
void ovUiRun(const OvSnapshot *snap, int *keepOpen);   /* overlay_ui.cpp, render thread */
void ovUiOpened(int tab, int page);                     /* overlay_ui.cpp, render thread */

#ifdef __cplusplus
}
#endif

#endif /* OV_BRIDGE_H */
