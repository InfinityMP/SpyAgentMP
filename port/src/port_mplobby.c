/**
 * port_mplobby.c - the setup screen's online lobby rules (see port_mplobby.h).
 *
 * Two kinds of state travel, both opaque to the netcode:
 *   - the match settings, owned by the host: captured as text (the format
 *     Load / Save Settings uses) a few times a second, published when they
 *     change, applied by every guest;
 *   - each player's own choices (their character), owned by that player:
 *     "char=<n>" lines every member publishes about their own slot and
 *     applies for everyone else's.
 */
#include <stdio.h>
#include <string.h>
#include <ultra64.h>
#include "port_mplobby.h"
#include "port_net.h"

extern f32 portFovLocal(void);           /* video.c */
extern s32 portScreenAspectMilli(void);  /* video.c */

extern void init_mp_options_for_scenario(s32 numplayers);   /* front.c */
extern const char *portProfileActive(s32 player);           /* port_profiles.c: "" = none */
extern s32 selected_num_players;
extern s32 player_char[4];

#define SETTINGS_TEXT_MAX    4096
#define MEMBER_TEXT_MAX      64
#define PUBLISH_EVERY_FRAMES 10     /* ~6 a second: changes show up at once to a player */
#define LOBBY_SLOTS          4

static struct
{
    s32 appliedVersion;         /* guest: the host's settings version in force here */
    s32 appliedMemberVersion;   /* the members' states version in force here */
    s32 frame;
} s;

s32 portMpLobbyActive(void)
{
    return portNetInLobby();
}

/* the lobby's members are the players (a lone host still sets up for two) */
static void followMemberCount(void)
{
    s32 players = portNetMemberCount();

    if (players < 2)
    {
        players = 2;
    }
    if (players != selected_num_players)
    {
        init_mp_options_for_scenario(players);
    }
}

static void hostPublish(void)
{
    static char text[SETTINGS_TEXT_MAX];
    s32 publishedLen;
    const u8 *published = portNetSettings(&publishedLen);
    const s32 len = portMpSettingsCapture(text, sizeof(text));

    if (len <= 0)
    {
        return;
    }
    if (len != publishedLen || memcmp(text, published, (size_t) len) != 0)
    {
        portNetPublishSettings((const u8 *) text, len);
    }
}

static void guestApply(void)
{
    static char text[SETTINGS_TEXT_MAX + 1];
    s32 len;
    const u8 *settings;

    if (portNetSettingsVersion() == s.appliedVersion)
    {
        return;
    }
    s.appliedVersion = portNetSettingsVersion();
    settings = portNetSettings(&len);
    if (len <= 0 || len > SETTINGS_TEXT_MAX)
    {
        return;
    }
    memcpy(text, settings, (size_t) len);
    text[len] = '\0';
    portMpSettingsApply(text);   /* parses in place */
}

/* this machine's player: what it chose for itself, for everyone */
static void publishOwnChoices(void)
{
    char text[MEMBER_TEXT_MAX];
    const s32 me = portMpLobbyLocalPlayer();
    s32 len;

    if (me < 0 || me >= LOBBY_SLOTS)
    {
        return;
    }
    /* fov and screen: the host packs them into the match start, which every
     * machine must simulate alike (video.c portNetLockSet) */
    len = snprintf(text, sizeof(text), "char=%d\nfov=%d\nscreen=%d\n", (int) player_char[me],
                   (int) (portFovLocal() * 100.0f + 0.5f), (int) portScreenAspectMilli());
    if (len > 0 && len < (s32) sizeof(text))
    {
        portNetPublishMemberState((const u8 *) text, len);   /* sent only when it changed */
    }
}

/** A member's published number (fov, screen), or this machine's own for
 *  its own slot; `fallback` when they published none. */
s32 portMpLobbyMemberInt(s32 slot, const char *key, s32 fallback)
{
    char text[MEMBER_TEXT_MAX];
    char pat[24];
    const u8 *data;
    const char *at;
    s32 len, v;

    if (slot == portMpLobbyLocalPlayer())
    {
        if (strcmp(key, "fov") == 0)    return (s32) (portFovLocal() * 100.0f + 0.5f);
        if (strcmp(key, "screen") == 0) return portScreenAspectMilli();
        return fallback;
    }
    data = portNetMemberState(slot, &len);
    if (data == NULL || len <= 0 || len >= (s32) sizeof(text))
    {
        return fallback;
    }
    memcpy(text, data, (size_t) len);
    text[len] = '\0';
    snprintf(pat, sizeof(pat), "%s=", key);
    at = strstr(text, pat);
    return (at != NULL && sscanf(at + strlen(pat), "%d", &v) == 1) ? v : fallback;
}

/* one member's published choices, into their slot */
static void applyChoices(s32 slot, const u8 *data, s32 len)
{
    char text[MEMBER_TEXT_MAX];
    const char *at;
    s32 character;

    if (len <= 0 || len >= (s32) sizeof(text))
    {
        return;
    }
    memcpy(text, data, (size_t) len);
    text[len] = '\0';
    at = strstr(text, "char=");
    if (at != NULL && sscanf(at + 5, "%d", &character) == 1)
    {
        player_char[slot] = character;
    }
}

/* this machine's name online: the profile its Player Options panel shows
 * (the panel of our player's slot), else player 1's on this machine; with no
 * profile at all, the name as it is. Renaming sends it to everyone. */
static void followProfileName(void)
{
    const s32 me = portMpLobbyLocalPlayer();
    const char *name = (me >= 0) ? portProfileActive(me) : "";

    if (name[0] == '\0')
    {
        name = portProfileActive(0);
    }
    if (name[0] != '\0' && strcmp(name, portNetName()) != 0)
    {
        portNetSetName(name);
    }
}

/* everyone else's choices, whenever any changed */
static void applyOthersChoices(void)
{
    const s32 me = portMpLobbyLocalPlayer();
    s32 slot;

    if (portNetMemberStateVersion() == s.appliedMemberVersion)
    {
        return;
    }
    s.appliedMemberVersion = portNetMemberStateVersion();
    for (slot = 0; slot < LOBBY_SLOTS; slot++)
    {
        s32 len;
        const u8 *data = (slot != me) ? portNetMemberState(slot, &len) : NULL;
        if (data != NULL)
        {
            applyChoices(slot, data, len);
        }
    }
}

void portMpLobbyMenuTick(void)
{
    if (!portMpLobbyActive())
    {
        s.appliedVersion = -1;   /* the next lobby's state applies on arrival */
        s.appliedMemberVersion = -1;
        return;
    }
    followMemberCount();
    followProfileName();
    publishOwnChoices();
    applyOthersChoices();
    if (portNetIsHost())
    {
        if (++s.frame >= PUBLISH_EVERY_FRAMES)
        {
            s.frame = 0;
            hostPublish();
        }
    }
    else
    {
        guestApply();
    }
}

s32 portMpLobbyRowEditable(PortMpSetupRow row)
{
    if (!portMpLobbyActive())
    {
        return 1;
    }
    if (row == PORT_MPROW_PLAYERS)
    {
        return 0;   /* whoever is in the lobby plays */
    }
    if (row == PORT_MPROW_PLAYER_OPTIONS)
    {
        return 1;   /* everyone sets up their own player */
    }
    return portNetIsHost();
}

s32 portMpLobbyLocalPlayer(void)
{
    return portMpLobbyActive() ? portNetLocalSlot() : -1;
}

s32 portMpLobbyPlayerPad(s32 player)
{
    if (!portMpLobbyActive())
    {
        return player;
    }
    return (player == portNetLocalSlot()) ? 0 : -1;
}

const char *portMpLobbyStartLabel(s32 *enabled)
{
    if (!portMpLobbyActive())
    {
        return NULL;
    }
    if (portNetIsHost())
    {
        *enabled = portNetAllReady();   /* 2+ players, every guest READY */
        return "START\n";
    }
    *enabled = 1;
    return portNetGetReady() ? "UNREADY\n" : "READY\n";
}

s32 portMpLobbyStartPressed(void)
{
    if (!portMpLobbyActive())
    {
        return 1;
    }
    if (portNetIsHost())
    {
        if (portNetAllReady())
        {
            portNetHostStartMatch();   /* everyone enters through the menus' start hook */
        }
    }
    else
    {
        portNetSetReady(!portNetGetReady());
    }
    return 0;
}
