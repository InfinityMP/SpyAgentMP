/**
 * port_mpentry.c - the MULTIPLAYER entry pages (see port_mpentry.h).
 *
 * Pages, all on the mode select's four-row grid (rows at y 188/220/252/284,
 * picked by the cursor's height like the difficulty and mode menus):
 *   MODE        desktop: 1. LOCAL  2. INTERNET (the overlay's ONLINE tab, over
 *               this page: closing it comes back here)
 *               browser: 1. LOCAL  2. HOST  3. JOIN
 *   LOBBIES     the lobbies found, ENTER ADDRESS (desktop), REFRESH
 *   ADDRESS     typing a host's address (desktop LAN)
 *   CONNECTING  hosting / joining in progress; becomes ONLINE once in a lobby
 * A status line under the rows reports what the network last said.
 */
#include <stdio.h>
#include <string.h>
#include <ultra64.h>
#include <bondconstants.h>
#include <joy.h>
#include <music.h>
#include <snd.h>
#include "game/front.h"
#include "game/textrelated.h"
#include "port_mpentry.h"
#include "port_net.h"
#include "port_osk.h"
#include "port_overlay.h"

/* front.c's menu primitives */
extern Gfx *frontPrintText(Gfx *gdl, s32 *x, s32 *y, s8 *text, s32 chars, s32 font, s32 color, s32 viewx, s32 viewy,
                           s32 arg9, s32 arga);
extern s16 viGetX(void);
extern s16 viGetY(void);
extern const char *portProfileActive(s32 player);   /* port_profiles.c: "" = none */

/* ---- layout (the mode select's own coordinates) ---------------------------------- */
#define ROW_COUNT_MAX   4
#define ROW_FIRST_Y     0xBC    /* 188 */
#define ROW_STEP        0x20    /* 32 */
#define ROW_NUMBER_X    0x96
#define ROW_LABEL_X     0xAA
#define ROW_BAND_LEFT   0x94
#define ROW_BAND_RIGHT  0xAF    /* + the label's width */
#define ROW_BAND_ALPHA  0x32
#define STATUS_Y        0x13C
#define TEXT_ON         0xFF
#define TEXT_DIM        0x70
#define LABEL_MAX       48

#define SELECT_BUTTONS  (START_BUTTON | Z_TRIG | A_BUTTON)
#define ADDRESS_MAX     48      /* "192.168.100.200:27077", or a host name */
#define LOBBY_NAME_MAX  32

typedef enum Page
{
    PAGE_CLOSED = 0,
    PAGE_MODE,
    PAGE_LOBBIES,
    PAGE_ADDRESS,
    PAGE_CONNECTING
} Page;

typedef enum RowAction
{
    ROW_NONE = 0,
    ROW_LOCAL,
    ROW_HOST,
    ROW_JOIN,
    ROW_INTERNET,    /* desktop: the overlay's rooms */
    ROW_LOBBY,       /* arg = lobby index */
    ROW_ADDRESS,
    ROW_REFRESH
} RowAction;

typedef struct Row
{
    RowAction action;
    s32 arg;
    s32 enabled;
    char label[LABEL_MAX];
} Row;

static struct
{
    Page page;
    Page returnTo;               /* where CONNECTING falls back to on failure */
    Row rows[ROW_COUNT_MAX];
    s32 rowCount;
    s32 firstRow;                /* grid slot of rows[0] (MODE keeps vanilla's 220) */
    s32 highlighted;             /* -1 = none */
    char address[ADDRESS_MAX];
    char status[64];
    s32 listVersion;             /* portNetLobbyListVersion when the search started */
    s32 statusVersion;           /* portNetStatusVersion when the search started */
    s32 searching;
    s32 lobbyPage;               /* LOBBIES: which page of the list is shown */
    s32 foundText;               /* the status line is the search result (gets the page) */
} s;

#define PAGE_PREV_BUTTONS (L_TRIG | L_CBUTTONS)
#define PAGE_NEXT_BUTTONS (R_TRIG | R_CBUTTONS)

/* ---- small helpers ---------------------------------------------------------------------- */

static void playSelect(void)
{
    sndPlaySfx(g_musicSfxBufferPtr, DOOR_METAL_CLOSE_SFX, 0);
}

static void playBack(void)
{
    sndPlaySfx(g_musicSfxBufferPtr, DOOR_METAL_CLOSE2_SFX, 0);
}

static void setStatus(const char *text)
{
    snprintf(s.status, sizeof(s.status), "%s", (text != NULL) ? text : "");
    s.foundText = 0;
}

static void addRow(RowAction action, s32 arg, s32 enabled, const char *label)
{
    Row *r;

    if (s.rowCount >= ROW_COUNT_MAX)
    {
        return;
    }
    r = &s.rows[s.rowCount++];
    r->action = action;
    r->arg = arg;
    r->enabled = enabled;
    snprintf(r->label, sizeof(r->label), "%s", label);
}

static s32 rowY(s32 i)
{
    return ROW_FIRST_Y + (s.firstRow + i) * ROW_STEP;
}

/* the row under the cursor: thresholds halfway between rows, as vanilla */
static s32 rowAtCursor(void)
{
    s32 i;
    for (i = s.rowCount - 1; i >= 0; i--)
    {
        if (cursor_v_pos >= (f32) (rowY(i) - (ROW_STEP - 23)))
        {
            return i;
        }
    }
    return 0;
}

static s32 typingAllowed(void)
{
    /* only the LAN joins by address; the browser's lobbies are all listed */
    return strcmp(portNetTransportName(), "lan") == 0;
}

/* ---- page contents ---------------------------------------------------------------------- */

static void buildModePage(void)
{
    s.rowCount = 0;
    s.firstRow = 1;   /* vanilla's rows: 220 / 252 / 284 */
#ifndef __EMSCRIPTEN__
    /* LOCAL waits while a room is open or being joined: INTERNET has it */
    addRow(ROW_LOCAL, 0, portMpEntryLocalAvailable() && !portNetInLobby() && portNetState() != PORTNET_CONNECTING, "LOCAL");
    addRow(ROW_INTERNET, 0, 1, "INTERNET");
#else
    addRow(ROW_LOCAL, 0, portMpEntryLocalAvailable(), "LOCAL");
    addRow(ROW_HOST, 0, 1, "HOST");
    addRow(ROW_JOIN, 0, 1, "JOIN");
#endif
}

/* LOBBIES: rows the list may use (the rest are ENTER ADDRESS and REFRESH) */
static s32 lobbySlots(void)
{
    return ROW_COUNT_MAX - 1 - (typingAllowed() ? 1 : 0);
}

static s32 lobbyPages(void)
{
    const s32 n = portNetLobbyCount();
    return (n <= 0) ? 1 : (n + lobbySlots() - 1) / lobbySlots();
}

/* the search result, with the page when the list has more than one */
static void setFoundStatus(void)
{
    char found[64];
    const s32 n = portNetLobbyCount();

    if (lobbyPages() > 1)
    {
        snprintf(found, sizeof(found), "%d LOBBIES - PAGE %d/%d - L/R", (int) n, (int) s.lobbyPage + 1,
                 (int) lobbyPages());
    }
    else
    {
        snprintf(found, sizeof(found), (n == 1) ? "1 LOBBY FOUND" : "%d LOBBIES FOUND", (int) n);
    }
    setStatus(found);
    s.foundText = 1;
}

static void buildLobbyPage(void)
{
    const s32 slots = lobbySlots();
    s32 i;

    if (s.lobbyPage >= lobbyPages())
    {
        s.lobbyPage = lobbyPages() - 1;
    }
    s.rowCount = 0;
    s.firstRow = 0;
    for (i = s.lobbyPage * slots; i < portNetLobbyCount() && i < (s.lobbyPage + 1) * slots; i++)
    {
        PortNetLobbyInfo info;
        char label[LABEL_MAX];
        if (portNetLobbyGet(i, &info))
        {
            snprintf(label, sizeof(label), "%s  %d/%d", info.name, (int) info.players, (int) info.max);
            addRow(ROW_LOBBY, i, info.players < info.max, label);
        }
    }
    if (typingAllowed())
    {
        addRow(ROW_ADDRESS, 0, 1, "ENTER ADDRESS");
    }
    addRow(ROW_REFRESH, 0, 1, "REFRESH");
}

static void buildAddressPage(void)
{
    char label[LABEL_MAX];

    s.rowCount = 0;
    s.firstRow = 1;
    snprintf(label, sizeof(label), "%s_", s.address);
    addRow(ROW_NONE, 0, 1, label);
}

static void buildConnectingPage(void)
{
    s.rowCount = 0;
    s.firstRow = 1;
    addRow(ROW_NONE, 0, 1, (s.returnTo == PAGE_MODE) ? "OPENING LOBBY..." : "JOINING...");
}

static void rebuild(void)
{
    switch (s.page)
    {
        case PAGE_MODE:       buildModePage();       break;
        case PAGE_LOBBIES:    buildLobbyPage();      break;
        case PAGE_ADDRESS:    buildAddressPage();    break;
        case PAGE_CONNECTING: buildConnectingPage(); break;
        default:              s.rowCount = 0;        break;
    }
}

static void goTo(Page page)
{
    s.page = page;
    s.highlighted = -1;
    rebuild();
}

/* ---- network requests ------------------------------------------------------------------ */

static void beginConnecting(Page returnTo)
{
    s.returnTo = returnTo;
    goTo(PAGE_CONNECTING);
}

static void hostLobby(void)
{
    char name[LOBBY_NAME_MAX];
    snprintf(name, sizeof(name), "%s's game", portNetName());
    setStatus("");
    portNetHost(name);
    beginConnecting(PAGE_MODE);
}

static void refreshLobbies(void)
{
    setStatus("SEARCHING...");
    s.searching = 1;
    s.listVersion = portNetLobbyListVersion();
    s.statusVersion = portNetStatusVersion();
    portNetListLobbies();
}

/* the answer to the search: a new list (also an empty one), or an error */
static void watchSearch(void)
{
    if (!s.searching)
    {
        return;
    }
    if (portNetLobbyListVersion() != s.listVersion)
    {
        s.searching = 0;
        s.lobbyPage = 0;
        setFoundStatus();
    }
    else if (portNetStatusVersion() != s.statusVersion)
    {   /* the transport reported a problem instead (no server, no socket) */
        s.searching = 0;
        setStatus(portNetStatus());
    }
}

static void joinLobby(const char *id)
{
    setStatus("");
    portNetJoin(id);
    beginConnecting(PAGE_LOBBIES);
}

/* ---- per page input ---------------------------------------------------------------------- */

static void askAddress(void);

static PortMpEntryResult activateRow(const Row *row)
{
    PortNetLobbyInfo info;

    playSelect();
    switch (row->action)
    {
        case ROW_LOCAL:
#ifndef __EMSCRIPTEN__
            portOverlaySetInternet(0);
#endif
            return PORT_MPENTRY_LOCAL;
#ifndef __EMSCRIPTEN__
        case ROW_INTERNET:   /* the overlay's dossier has the rooms (port_overlay.h); B there comes back here */
            portOverlaySetInternet(1);
            portOverlayOpen(PORT_OVERLAY_TAB_ONLINE, portNetInLobby() ? -1 : PORT_OVERLAY_PAGE_FIND);
            break;
#else
        case ROW_HOST:   /* the browser has no overlay: these pages */
            hostLobby();
            break;
        case ROW_JOIN:
            goTo(PAGE_LOBBIES);
            refreshLobbies();
            break;
#endif
        case ROW_LOBBY:
            if (portNetLobbyGet(row->arg, &info))
            {
                joinLobby(info.id);
            }
            break;
        case ROW_ADDRESS:
            askAddress();
            break;
        case ROW_REFRESH:
            refreshLobbies();
            break;
        default:
            break;
    }
    return PORT_MPENTRY_STAY;
}

static PortMpEntryResult pointAndSelect(void)
{
    const s32 i = rowAtCursor();

    s.highlighted = i;
    if (s.rows[i].enabled && joyGetButtonsPressedThisFrame(0, SELECT_BUTTONS))
    {
        return activateRow(&s.rows[i]);
    }
    return PORT_MPENTRY_STAY;
}

/* what an address may hold: "192.168.1.20", "192.168.1.20:27077", a host name */
static s32 addressChar(char c)
{
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
        || c == '.' || c == ':' || c == '-';
}

static void askAddress(void)
{
    PortOskRequest ask;

    memset(&ask, 0, sizeof(ask));
    ask.title = "HOST ADDRESS";
    ask.start = s.address;
    ask.maxLen = ADDRESS_MAX - 1;
    ask.allow = addressChar;
    ask.pad = 0;
    portOskOpen(&ask);
    goTo(PAGE_ADDRESS);
}

/* ADDRESS: the keyboard's answer - OK joins, BACK returns to the list */
static void typeAddress(void)
{
    switch (portOskTick())
    {
        case PORT_OSK_ACCEPTED:
            snprintf(s.address, sizeof(s.address), "%s", portOskText());
            joinLobby(s.address);
            break;
        case PORT_OSK_CANCELLED:
            goTo(PAGE_LOBBIES);
            break;
        default:
            if (!portOskIsOpen())
            {
                goTo(PAGE_LOBBIES);
            }
            break;
    }
}

/* CONNECTING: wait for the lobby, or fall back with the reason */
static PortMpEntryResult watchConnection(void)
{
    if (portNetInLobby())
    {
        s.page = PAGE_CLOSED;
        return PORT_MPENTRY_ONLINE;
    }
    if (portNetState() != PORTNET_CONNECTING)
    {   /* refused, unreachable, no answer: say why where it was asked */
        setStatus(portNetStatus());
        goTo(s.returnTo);
    }
    return PORT_MPENTRY_STAY;
}

/* ---- public ------------------------------------------------------------------------------ */

s32 portMpEntryLocalAvailable(void)
{
    return joyGetControllerCount() >= 2;
}

s32 portMpEntryAvailable(void)
{
    return 1;   /* HOST and JOIN need one controller; LOCAL checks its own */
}

void portMpEntryOpen(void)
{
    /* online, you are the profile player 1 plays as (port_profiles.c) */
    const char *profile = portProfileActive(0);

    if (profile[0] != '\0')
    {
        portNetSetName(profile);
    }
    memset(&s, 0, sizeof(s));
    goTo(PAGE_MODE);
}

s32 portMpEntryIsOpen(void)
{
    return s.page != PAGE_CLOSED;
}

void portMpEntryClose(void)
{
    s.page = PAGE_CLOSED;
}

PortMpEntryResult portMpEntryInterface(void)
{
    const s32 back = joyGetButtonsPressedThisFrame(0, B_BUTTON) != 0;

    switch (s.page)
    {
        case PAGE_MODE:
            if (back)
            {
                playBack();
                s.page = PAGE_CLOSED;
#ifndef __EMSCRIPTEN__
                /* out of MULTIPLAYER: the room goes with it, and the player is
                 * told which (nothing to tell with no room) */
                {
                    const char *told = portNetExitMessage();
                    portNetLeave();
                    portOverlaySetInternet(0);
                    if (told != NULL)
                    {
                        portOverlayToast("", told, PORT_OVERLAY_TOP_RIGHT, 4.0f);
                    }
                }
#endif
                return PORT_MPENTRY_BACK;
            }
            buildModePage();   /* a pad may be plugged in or out */
            return pointAndSelect();

        case PAGE_LOBBIES:
            if (back)
            {
                playBack();
                setStatus("");
                goTo(PAGE_MODE);
                return PORT_MPENTRY_STAY;
            }
            watchSearch();
            if (lobbyPages() > 1)
            {   /* L / R (or C-left / C-right) turn the pages of a long list */
                const s32 step = joyGetButtonsPressedThisFrame(0, PAGE_NEXT_BUTTONS) ? 1
                               : joyGetButtonsPressedThisFrame(0, PAGE_PREV_BUTTONS) ? -1 : 0;
                if (step != 0)
                {
                    s.lobbyPage = (s.lobbyPage + step + lobbyPages()) % lobbyPages();
                    playSelect();
                    if (s.foundText || s.status[0] == '\0')
                    {
                        setFoundStatus();
                    }
                }
            }
            buildLobbyPage();
            return pointAndSelect();

        case PAGE_ADDRESS:
            typeAddress();   /* the keyboard owns the input (port_osk.c) */
            return PORT_MPENTRY_STAY;

        case PAGE_CONNECTING:
            if (back)
            {
                playBack();
                portNetLeave();
                setStatus("CANCELLED");
                goTo(s.returnTo);
                return PORT_MPENTRY_STAY;
            }
            return watchConnection();

        default:
            return PORT_MPENTRY_BACK;
    }
}

Gfx *portMpEntryDraw(Gfx *DL)
{
    s32 i;

    for (i = 0; i < s.rowCount; i++)
    {
        const Row *row = &s.rows[i];
        const s32 color = row->enabled ? TEXT_ON : TEXT_DIM;
        char number[8];
        s32 x, y, w, h;

        if (row->action != ROW_NONE)
        {
            snprintf(number, sizeof(number), "%d.\n", (int) i + 1);
            x = ROW_NUMBER_X;
            y = rowY(i);
            DL = frontPrintText(DL, &x, &y, (s8 *) number, (s32) ptrFontZurichBoldChars, (s32) ptrFontZurichBold, color,
                                viGetX(), viGetY(), 0, 0);
        }
        textMeasure(&h, &w, (char *) row->label, ptrFontZurichBoldChars, ptrFontZurichBold, 0);
        if (i == s.highlighted && row->enabled && row->action != ROW_NONE)
        {
            DL = microcode_constructor_related_to_menus(DL, ROW_BAND_LEFT, rowY(i) - 2, w + ROW_BAND_RIGHT,
                                                         rowY(i) + 0x0E, ROW_BAND_ALPHA);
        }
        x = ROW_LABEL_X;
        y = rowY(i);
        DL = frontPrintText(DL, &x, &y, (s8 *) row->label, (s32) ptrFontZurichBoldChars, (s32) ptrFontZurichBold, color,
                            viGetX(), viGetY(), 0, 0);
    }
    if (s.status[0] != '\0')
    {
        s32 x = ROW_LABEL_X;
        s32 y = STATUS_Y;
        DL = frontPrintText(DL, &x, &y, (s8 *) s.status, (s32) ptrFontZurichBoldChars, (s32) ptrFontZurichBold, TEXT_DIM,
                            viGetX(), viGetY(), 0, 0);
    }
    return DL;
}
