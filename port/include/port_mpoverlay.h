/**
 * port_mpoverlay.h - the multiplayer setup as rows, for the overlay's GAME and
 * PLAYER tabs (port/src/overlay). front.c fills them, where the setup lives;
 * a change goes back as one key and one value, through the same .gemp
 * settings text Load Settings and the online lobby use (so Rare's rules apply:
 * a scenario's locks, its fixed limits), and the lobby republishes it.
 *
 * Sim thread only, between frames (the overlay calls these from front.c's
 * menu tick).
 */
#ifndef PORT_MPOVERLAY_H
#define PORT_MPOVERLAY_H

#ifdef __cplusplus
extern "C" {
#endif

#define PORT_MPOV_ROWS     48
#define PORT_MPOV_CHOICES  24
#define PORT_MPOV_TEXT     40

enum
{
    PORT_MPOV_SEC_MATCH = 0,     /* scenario, arena, limits, weapons, teams */
    PORT_MPOV_SEC_PLAYERS,       /* health, team side, per player */
    PORT_MPOV_SEC_RULES,         /* the Gameplay Options switches */
    PORT_MPOV_SEC_CHEATS         /* multiplayer's own cheats */
};

typedef struct PortMpOvRow
{
    char key[24];                /* the .gemp key (scenario, level, time, health2, mp_paintball...) */
    char label[PORT_MPOV_TEXT];
    char value[PORT_MPOV_TEXT];  /* what is in force, as shown */
    int section;
    int locked;                  /* Rare's rules fix it now (YOLT's limits, Golden Gun's weapons) */
    int count;                   /* choices; 0 = shown only */
    int cur;                     /* the choice in force, -1 = none of them */
    int values[PORT_MPOV_CHOICES];
    char choice[PORT_MPOV_CHOICES][PORT_MPOV_TEXT];
} PortMpOvRow;

/* the setup in force; returns the rows written. online: the room's settings
 * (random weapon sets are left out: each machine would roll its own) */
int portMpOvDescribe(PortMpOvRow *rows, int cap, int online);

/* one change: a row's key and one of its values. 0 = refused */
int portMpOvSet(const char *key, int value);

/* a custom weapon set's catalog entry by item number (front.c) */
const char *portMpOvWeaponName(int item);

/* the port's own cheats (Line Mode, Sniper/Rocket, Enemy FF, Unlock Doors):
 * never earned, always offered; set outside a mission, which picks them up */
/* the arenas' icons (Rare's stage select photos): the texture of arena i, the
 * "level" row's values; -1 past the last */
int portMpOvArenaCount(void);
int portMpOvArenaTexture(int arena);
int portMpOvCheatCount(void);
const char *portMpOvCheatName(int k);
int portMpOvCheatOn(int k);
void portMpOvCheatSet(int k, int on);

/* saved match settings (Data/MatchSettings/<name>.gemp, port_mpsettings.c lists
 * them): put one in force, or save the settings in force. 1 = done */
int portMpOvMatchLoad(const char *name);
int portMpOvMatchSave(const char *name);

/* the characters, in the pickers' order */
int portMpOvCharCount(void);
int portMpOvCharAt(int pos);                    /* -> mp_chr_setup index */
const char *portMpOvCharName(int c);            /* no trailing newline */
int portMpOvCharPhoto(int c);                   /* the portrait (MPCHRSELIMAGES), 14 = the "who?" one */
int portMpOvPlayerChar(int player);             /* in force; -1 = the player's own default */
void portMpOvSetPlayerChar(int player, int c);

#ifdef __cplusplus
}
#endif

#endif
