/**
 * port_mplobbyview.c - the online lobby on the setup screen (see
 * port_mplobbyview.h).
 *
 * Coordinates are the menus' 440 x 330 space. The crest sits at x 292-375,
 * y 48-121 on the setup paper, which ends at x 388; the setup's rows run from
 * x 57 at y 121, 20 apart, down to 281.
 */
#include <stdio.h>
#include <string.h>
#include <ultra64.h>
#include <bondconstants.h>
#include "game/front.h"
#include "game/textrelated.h"
#include "port_mplobby.h"
#include "port_mplobbyview.h"
#include "port_net.h"
#include "port_osk.h"

/* front.c's menu primitives */
extern Gfx *frontPrintText(Gfx *gdl, s32 *x, s32 *y, s8 *text, s32 chars, s32 font, s32 color, s32 viewx, s32 viewy,
                           s32 arg9, s32 arga);
extern s16 viGetX(void);
extern s16 viGetY(void);

#define INK            0xFF
#define DIM            0x70
#define LOBBY_SLOTS    4

/* the roster, under the crest */
#define ROSTER_LEFT    0x124   /* 292 */
#define ROSTER_RIGHT   0x17E   /* 382: the paper's edge, less a margin */
#define ROSTER_TOP     0x7E    /* 126 */
#define ROSTER_LINE    0x0E    /* the name, then its state under it */
#define ROSTER_STEP    0x22    /* a player: two lines and a gap; four end at ~y 256 */
#define ROSTER_GAP     4       /* text kept this far from the crest / a column */

/* the LOBBY page, where the setup's rows are */
#define PAGE_TITLE_X   0x37
#define PAGE_TITLE_Y   0x5F
#define PAGE_LEFT      0x39
#define PAGE_RIGHT     0x182
#define PLAYERS_TOP    0x79    /* 121, the setup's first row */
#define PLAYERS_STEP   0x10
#define COLUMN_STATE   0xC8    /* 200 */
#define COLUMN_LINK    0x12C   /* 300 */
#define CHAT_TOP       0xBE    /* 190 */
#define CHAT_STEP      0x0E
#define CHAT_ROWS      6
#define INPUT_Y        0x119   /* 281, the setup's bottom row */

#define TEXT_MAX       128     /* one chat message ("name: text"), or a line of one */
#define CHAT_TYPED_MAX 54      /* a line, leaving the net's 80 room for "name: " */

static struct
{
    s32 pageOpen;
    s32 pageWanted;   /* open it once in a lobby (portMpLobbyViewOpenPageInLobby) */
    s32 chatting;     /* the keyboard is up for a chat line */
} s;

/* ---- text helpers ------------------------------------------------------------------------ */

static s32 widthOf(const char *text)
{
    s32 h = 0;
    s32 w = 0;

    textMeasure(&h, &w, (char *) text, ptrFontZurichBoldChars, ptrFontZurichBold, 0);
    return w;
}

static Gfx *printAt(Gfx *DL, s32 x, s32 y, const char *text, s32 colour)
{
    return frontPrintText(DL, &x, &y, (s8 *) text, (s32) ptrFontZurichBoldChars, (s32) ptrFontZurichBold, colour,
                          viGetX(), viGetY(), 0, 0);
}

/* the longest start of `src` that fits `width` */
static void fitStart(const char *src, char *dst, size_t cap, s32 width)
{
    size_t len;

    if (dst != src)
    {
        snprintf(dst, cap, "%s", src);
    }
    for (len = strlen(dst); len > 0 && widthOf(dst) > width; len--)
    {
        dst[len - 1] = '\0';
    }
}

/* `src` broken at spaces into lines of `width`; a word too long is cut */
static s32 wrap(const char *src, s32 width, char lines[][TEXT_MAX], s32 maxLines)
{
    s32 count = 0;

    while (*src != '\0' && count < maxLines)
    {
        char piece[TEXT_MAX];
        const size_t len = strlen(src);
        size_t take = 1;
        size_t lastSpace = 0;
        size_t i;

        for (i = 1; i <= len && i < TEXT_MAX; i++)
        {
            memcpy(piece, src, i);
            piece[i] = '\0';
            if (widthOf(piece) > width)
            {
                break;
            }
            take = i;
            if (src[i - 1] == ' ')
            {
                lastSpace = i;
            }
        }
        if (take < len && lastSpace > 0 && i <= len)
        {
            take = lastSpace;   /* break between words */
        }
        memcpy(lines[count], src, take);
        lines[count][take] = '\0';
        count++;
        src += take;
        while (*src == ' ')
        {
            src++;
        }
    }
    return count;
}

/* ---- what a player's state reads ---------------------------------------------------------- */

static const char *stateOf(const PortNetMemberInfo *m)
{
    if (m->isHost)
    {
        return "HOST";
    }
    return m->ready ? "READY" : "UNREADY";
}

static s32 stateColour(const PortNetMemberInfo *m)
{
    return (m->isHost || m->ready) ? INK : DIM;
}

static void linkOf(const PortNetMemberInfo *m, char *out, size_t cap)
{
    if (m->isYou)
    {
        snprintf(out, cap, "YOU");
    }
    else if (m->link == PORTNET_LINK_CONNECTING)
    {
        snprintf(out, cap, "...");
    }
    else
    {
        snprintf(out, cap, "%d ms", (int) m->rtt);
    }
}

/* ---- the chat, on the keyboard (port_osk.c) ----------------------------------------------- */

static void stopChatting(void)
{
    if (s.chatting)
    {
        portOskClose();
        s.chatting = 0;
    }
}

static void startChatting(void)
{
    PortOskRequest ask;

    if (portOskIsOpen())
    {
        return;
    }
    memset(&ask, 0, sizeof(ask));
    ask.title = "SAY";
    ask.maxLen = CHAT_TYPED_MAX;
    ask.pad = PLAYER_1;
    portOskOpen(&ask);
    s.chatting = 1;
}

/* the keyboard's answer: OK sends the line */
static void chatTick(void)
{
    switch (portOskTick())
    {
        case PORT_OSK_ACCEPTED:
            portNetChatSend(portOskText());
            s.chatting = 0;
            break;
        case PORT_OSK_CANCELLED:
            s.chatting = 0;
            break;
        default:
            s.chatting = portOskIsOpen();
            break;
    }
}

/* ---- public: state ---------------------------------------------------------------------- */

void portMpLobbyViewClosePage(void)
{
    stopChatting();
    s.pageOpen = 0;
}

void portMpLobbyViewOpenPageInLobby(void)
{
    s.pageWanted = 1;
}

void portMpLobbyViewMenuTick(void)
{
    const s32 onSetup = portMpLobbyActive() && current_menu == MENU_MP_OPTIONS;

    if (s.pageOpen && !onSetup)
    {
        portMpLobbyViewClosePage();
    }
    else if (s.pageWanted && onSetup)
    {
        s.pageWanted = 0;
        s.pageOpen = 1;
    }
}

s32 portMpLobbyViewPageOpen(void)
{
    return s.pageOpen && portMpLobbyActive();
}

void portMpLobbyViewTogglePage(void)
{
    if (s.pageOpen)
    {
        portMpLobbyViewClosePage();
    }
    else if (portMpLobbyActive())
    {
        s.pageOpen = 1;
    }
}

const char *portMpLobbyViewTabLabel(void)
{
    return s.pageOpen ? "SETUP\n" : "LOBBY\n";
}

s32 portMpLobbyViewPageInterface(void)
{
    if (!s.chatting)
    {
        return 0;
    }
    chatTick();
    return 1;
}

void portMpLobbyViewPageSelect(void)
{
    startChatting();
}

/* ---- public: drawing --------------------------------------------------------------------- */

Gfx *portMpLobbyViewDrawRoster(Gfx *DL)
{
    s32 slot;
    s32 row = 0;

    if (!portMpLobbyActive())
    {
        return DL;
    }
    for (slot = 0; slot < LOBBY_SLOTS; slot++)
    {
        PortNetMemberInfo m;
        const char *state;
        char name[TEXT_MAX];
        s32 stateWidth;
        const s32 y = ROSTER_TOP + row * ROSTER_STEP;

        if (!portNetMemberInSlot(slot, &m))
        {
            continue;
        }
        state = stateOf(&m);
        stateWidth = widthOf(state);
        fitStart((m.name != NULL) ? m.name : "?", name, sizeof(name), ROSTER_RIGHT - ROSTER_LEFT);
        DL = printAt(DL, ROSTER_LEFT, y, name, INK);
        DL = printAt(DL, ROSTER_RIGHT - stateWidth, y + ROSTER_LINE, state, stateColour(&m));
        row++;
    }
    return DL;
}

static Gfx *drawPlayers(Gfx *DL)
{
    s32 slot;
    s32 row = 0;

    for (slot = 0; slot < LOBBY_SLOTS; slot++)
    {
        PortNetMemberInfo m;
        char text[TEXT_MAX];
        char link[16];
        const s32 y = PLAYERS_TOP + row * PLAYERS_STEP;

        if (!portNetMemberInSlot(slot, &m))
        {
            continue;
        }
        snprintf(text, sizeof(text), "%d. %s", (int) slot + 1, (m.name != NULL) ? m.name : "?");
        fitStart(text, text, sizeof(text), COLUMN_STATE - PAGE_LEFT - ROSTER_GAP);
        DL = printAt(DL, PAGE_LEFT, y, text, INK);
        DL = printAt(DL, COLUMN_STATE, y, stateOf(&m), stateColour(&m));
        linkOf(&m, link, sizeof(link));
        DL = printAt(DL, COLUMN_LINK, y, link, DIM);
        row++;
    }
    return DL;
}

/* the newest messages, wrapped, filling the chat rows from the bottom */
static Gfx *drawChat(Gfx *DL)
{
    char shown[CHAT_ROWS][TEXT_MAX];
    s32 room = CHAT_ROWS;   /* rows still empty, filled bottom up */
    s32 message;
    s32 i;

    for (message = 0; room > 0; message++)
    {
        char lines[CHAT_ROWS][TEXT_MAX];
        const char *text = portNetChatLine(message);
        s32 count;

        if (text == NULL)
        {
            break;
        }
        count = wrap(text, PAGE_RIGHT - PAGE_LEFT, lines, CHAT_ROWS);
        if (count > room)
        {
            count = room;   /* the oldest message shown keeps its first lines */
        }
        for (i = count - 1; i >= 0; i--)
        {
            snprintf(shown[--room], TEXT_MAX, "%s", lines[i]);
        }
    }
    if (room == CHAT_ROWS)
    {
        return printAt(DL, PAGE_LEFT, CHAT_TOP, "No messages yet.", DIM);
    }
    for (i = room; i < CHAT_ROWS; i++)
    {
        DL = printAt(DL, PAGE_LEFT, CHAT_TOP + (i - room) * CHAT_STEP, shown[i], INK);
    }
    return DL;
}

static Gfx *drawInput(Gfx *DL)
{
    return printAt(DL, PAGE_LEFT, INPUT_Y, "Press A, Enter or click to chat", DIM);
}

Gfx *portMpLobbyViewDrawPage(Gfx *DL)
{
    char title[TEXT_MAX];
    const char *name = portNetLobbyName();

    snprintf(title, sizeof(title), "LOBBY: %s", (name != NULL && name[0] != '\0') ? name : "-");
    fitStart(title, title, sizeof(title), ROSTER_LEFT - ROSTER_GAP - PAGE_TITLE_X);   /* clear of the crest */
    DL = printAt(DL, PAGE_TITLE_X, PAGE_TITLE_Y, title, INK);
    DL = drawPlayers(DL);
    DL = drawChat(DL);
    return drawInput(DL);
}
