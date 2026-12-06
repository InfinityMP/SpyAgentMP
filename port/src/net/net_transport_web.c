/**
 * net_transport_web.c - the browser transport: WebRTC data channels set up
 * through a small signaling server, implemented in JavaScript (port/web/net.js,
 * window.GempNet). This file is only the bridge: it forwards requests as
 * net.js command lines and turns net.js's text events into NetEvents.
 *
 * net.js events (one line each, fields separated by spaces):
 *   welcome <id>
 *   rooms\n<id> <players> <max> <host>|<name>\n...
 *   joined <lobby> <self> <host> <lobby name>
 *   peer <id> <name>          (already there)     peer-join <id> <name>
 *   peer-leave <id>           link <id> direct|relay       rtt <id> <ms>
 *   closed <why>              error <what>
 */
#include "net_transport.h"

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- JavaScript bridge --------------------------------------------------------------- */

EM_JS(int, jsNetCmd, (const char *line), {
    return (typeof window !== 'undefined' && window.GempNet) ? window.GempNet.cmd(UTF8ToString(line)) : 0;
});
EM_JS(int, jsNetEvent, (char *buf, int cap), {
    const e = (typeof window !== 'undefined' && window.GempNet) ? window.GempNet.nextEvent() : null;
    if (e == null) return 0;
    stringToUTF8(e, buf, cap);
    return 1;
});
EM_JS(void, jsNetSend, (int to, int ch, const unsigned char *p, int n), {
    if (window.GempNet) window.GempNet.send(to, ch, HEAPU8.subarray(p, p + n));
});
EM_JS(int, jsNetRecv, (int *from, int *ch, unsigned char *buf, int cap), {
    const m = window.GempNet ? window.GempNet.recv() : null;
    if (!m) return -1;
    HEAP32[from >> 2] = m.from;
    HEAP32[ch >> 2] = m.ch;
    const n = Math.min(cap, m.bytes.length);
    HEAPU8.set(m.bytes.subarray(0, n), buf);
    return n;
});

static void command(const char *fmt, const char *arg)
{
    char line[160];
    snprintf(line, sizeof(line), fmt, (arg != NULL) ? arg : "");
    jsNetCmd(line);
}

/* ---- event parsing --------------------------------------------------------------------- */

static NetLobbyEntry sLobbies[NET_LOBBY_LIST_MAX];

/* "<int> <rest>": the int, and the rest after the spaces */
static const char *takeInt(const char *s, s32 *out)
{
    char *end;
    *out = (s32) strtol(s, &end, 10);
    while (*end == ' ')
    {
        end++;
    }
    return end;
}

static void copyText(char *dst, size_t cap, const char *src)
{
    snprintf(dst, cap, "%s", src);
}

static s32 parseLobbyList(char *body)
{
    s32 n = 0;
    char *line = strchr(body, '\n');

    while (line != NULL && n < NET_LOBBY_LIST_MAX)
    {
        char *next = strchr(++line, '\n');
        char *bar;
        NetLobbyEntry *e = &sLobbies[n];
        char host[NET_NAME_MAX + 1] = "";

        if (next != NULL)
        {
            *next = '\0';
        }
        bar = strchr(line, '|');
        if (bar != NULL)
        {
            *bar = '\0';
            memset(e, 0, sizeof(*e));
            if (sscanf(line, "%47s %d %d %20[^\n]", e->id, &e->players, &e->max, host) >= 3)
            {
                copyText(e->host, sizeof(e->host), host);
                copyText(e->name, sizeof(e->name), bar + 1);
                n++;
            }
        }
        line = next;
    }
    return n;
}

/* one net.js line -> one NetEvent; 0 = nothing for the core (e.g. unknown) */
static s32 parseEvent(char *line, NetEvent *out)
{
    char *arg = strchr(line, ' ');
    const char *rest;

    memset(out, 0, sizeof(*out));
    if (arg != NULL)
    {
        *arg++ = '\0';
    }
    else
    {
        arg = line + strlen(line);
        if (strncmp(line, "rooms", 5) == 0 && line[5] == '\n')
        {   /* "rooms\n...": the list starts right after the word */
            arg = line + 5;
            line[5] = '\0';
        }
    }

    if (strcmp(line, "welcome") == 0)
    {
        out->type = NET_EV_READY;
        takeInt(arg, &out->self);
    }
    else if (strncmp(line, "rooms", 5) == 0)
    {
        out->type = NET_EV_LOBBY_LIST;
        out->lobbyCount = parseLobbyList(arg);
        out->lobbies = sLobbies;
    }
    else if (strcmp(line, "joined") == 0)
    {
        char name[NET_LOBBY_NAME_MAX + 1] = "";
        out->type = NET_EV_JOINED;
        sscanf(arg, "%47s %d %d %31[^\n]", out->lobbyId, &out->self, &out->host, name);
        copyText(out->text, sizeof(out->text), name);
    }
    else if (strcmp(line, "peer") == 0 || strcmp(line, "peer-join") == 0)
    {
        out->type = (line[4] == '-') ? NET_EV_PEER_JOINED : NET_EV_PEER_PRESENT;
        rest = takeInt(arg, &out->peer);
        copyText(out->text, sizeof(out->text), rest);
    }
    else if (strcmp(line, "peer-leave") == 0)
    {
        out->type = NET_EV_PEER_LEFT;
        takeInt(arg, &out->peer);
    }
    else if (strcmp(line, "link") == 0)
    {
        out->type = NET_EV_LINK;
        rest = takeInt(arg, &out->peer);
        out->value = (strcmp(rest, "direct") == 0) ? NET_LINK_DIRECT : NET_LINK_RELAYED;
    }
    else if (strcmp(line, "rtt") == 0)
    {
        out->type = NET_EV_RTT;
        rest = takeInt(arg, &out->peer);
        takeInt(rest, &out->value);
    }
    else if (strcmp(line, "closed") == 0)
    {
        out->type = NET_EV_CLOSED;
        copyText(out->text, sizeof(out->text), arg);
    }
    else if (strcmp(line, "error") == 0)
    {
        out->type = NET_EV_ERROR;
        copyText(out->text, sizeof(out->text), arg);
    }
    return out->type != NET_EV_NONE;
}

/* ---- NetTransport ---------------------------------------------------------------------- */

static void webOpen(const char *build, const char *playerName)
{
    char line[160];
    snprintf(line, sizeof(line), "connect %s %s", build, playerName);
    jsNetCmd(line);
}

static void webHost(const char *lobbyName, s32 maxPlayers)
{
    (void) maxPlayers;   /* the server's rooms hold 4 */
    command("host %s", lobbyName);
}

static void webJoin(const char *lobbyId)
{
    command("join %s", lobbyId);
}

static void webList(void)
{
    jsNetCmd("list");
}

static void webLeave(void)
{
    jsNetCmd("leave");
}

static void webAdvertise(s32 players, s32 maxPlayers)
{
    char line[32];
    snprintf(line, sizeof(line), "info %d/%d", (int) players, (int) maxPlayers);
    jsNetCmd(line);
}

static void webUpdate(void)
{
    /* net.js runs on the browser's event loop */
}

static s32 webPollEvent(NetEvent *out)
{
    static char line[4096];

    while (jsNetEvent(line, sizeof(line)))
    {
        if (parseEvent(line, out))
        {
            return 1;
        }
    }
    return 0;
}

static void webSend(s32 peer, NetChannel ch, const u8 *data, s32 len)
{
    jsNetSend(peer, (int) ch, data, len);
}

static s32 webRecv(s32 *fromPeer, NetChannel *ch, u8 *buf, s32 cap)
{
    int from = 0, channel = 0;
    const int n = jsNetRecv(&from, &channel, buf, cap);
    *fromPeer = from;
    *ch = (channel == 1) ? NET_CH_UNRELIABLE : NET_CH_RELIABLE;
    return n;
}

static const NetTransport sWeb = {
    "web",
    webOpen, webHost, webJoin, webList, webLeave, webAdvertise,
    webUpdate, webPollEvent, webSend, webRecv
};

const NetTransport *netTransportWeb(void)
{
    return &sWeb;
}

#else /* !__EMSCRIPTEN__ */

const NetTransport *netTransportWeb(void)
{
    return NULL;
}

#endif
