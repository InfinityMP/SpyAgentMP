/**
 * net_beholder.c - online rooms through Beholder (see net_beholder.h).
 *
 * beholder.dll exports 15 cdecl bh_* functions (InfinityMP/beholder,
 * beholder.h). It is loaded with LoadLibrary rather than linked, so the build
 * needs nothing extra and a game without the DLL simply has no online rooms.
 * Its sockaddr_in is mirrored by BhSockaddr below so this file includes no
 * platform networking header (net_socket.c stays the only one).
 */
#include "net_beholder.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "net_core.h"

#define BH_GAME        "goldeneyemp"
#define BH_ROOMS_MAX   (64 * 1024)

extern const char *portRootPath(const char *name);   /* main.c: <exe dir>/name */

static s32 sPublish = 1;

void netBhSetPublish(s32 on) { sPublish = on != 0; }
s32 netBhPublish(void)        { return sPublish; }

#if defined(_WIN32) && !defined(__EMSCRIPTEN__)

/* ---- the library's ABI ---------------------------------------------------------------- */

typedef struct BhSockaddr   /* struct sockaddr_in: 16 bytes, port and address in network order */
{
    u16 family;
    u8 port[2];
    u8 addr[4];
    u8 zero[8];
} BhSockaddr;

typedef struct BhEvent      /* bh_event */
{
    int kind;
    BhSockaddr addr;
    char text[160];
    char key[48];
    char name[48];
} BhEvent;

typedef int  (*BhInitFn)(const char *, const char *);
typedef int  (*BhHostStartFn)(const char *, const char *, const char *, int, const char *, int);
typedef void (*BhHostUpdateFn)(int, const char *);
typedef void (*BhVoidFn)(void);
typedef int  (*BhJoinFn)(const char *, const char *, const char *, const char *, int);
typedef void (*BhRoomsRefreshFn)(const char *);
typedef int  (*BhRoomsGetFn)(char *, int);
typedef int  (*BhOnPacketFn)(const u8 *, int, const BhSockaddr *);
typedef int  (*BhNextSendFn)(u8 *, int, BhSockaddr *);
typedef int  (*BhPollEventFn)(BhEvent *);
typedef const char *(*BhVersionFn)(void);

/* kernel32, declared here to keep <windows.h> out of a file that includes ultra64.h */
__declspec(dllimport) void *__stdcall LoadLibraryA(const char *name);
__declspec(dllimport) void *__stdcall GetProcAddress(void *module, const char *name);

static struct
{
    s32 tried, ok;
    BhInitFn init;
    BhHostStartFn hostStart;
    BhHostUpdateFn hostUpdate;
    BhVoidFn hostStop;
    BhJoinFn join;
    BhVoidFn cancelJoin;
    BhRoomsRefreshFn roomsRefresh;
    BhRoomsGetFn roomsGet;
    BhOnPacketFn onPacket;
    BhNextSendFn nextSend;
    BhPollEventFn pollEvent;
    BhVersionFn version;

    s32 hosting;
    s32 maxPlayers;
    char rooms[BH_ROOMS_MAX];
} b;

static void *loadSym(void *dll, const char *name, s32 *missing)
{
    void *p = GetProcAddress(dll, name);
    if (p == NULL)
    {
        netLog("beholder: beholder.dll has no %s", name);
        *missing = 1;
    }
    return p;
}

s32 netBhAvailable(void)
{
    const char *e;
    void *dll;
    s32 missing = 0;

    if (b.tried)
    {
        return b.ok;
    }
    b.tried = 1;
    e = getenv("GE_BEHOLDER");
    if (e != NULL && e[0] == '0')
    {
        netLog("beholder: off (GE_BEHOLDER=0)");
        return 0;
    }
    dll = LoadLibraryA(portRootPath("beholder.dll"));
    if (dll == NULL)
    {
        netLog("beholder: no beholder.dll next to the game - online rooms off, LAN and addresses only");
        return 0;
    }
    b.init = (BhInitFn) loadSym(dll, "bh_init", &missing);
    b.hostStart = (BhHostStartFn) loadSym(dll, "bh_host_start", &missing);
    b.hostUpdate = (BhHostUpdateFn) loadSym(dll, "bh_host_update", &missing);
    b.hostStop = (BhVoidFn) loadSym(dll, "bh_host_stop", &missing);
    b.join = (BhJoinFn) loadSym(dll, "bh_join", &missing);
    b.cancelJoin = (BhVoidFn) loadSym(dll, "bh_cancel_join", &missing);
    b.roomsRefresh = (BhRoomsRefreshFn) loadSym(dll, "bh_rooms_refresh", &missing);
    b.roomsGet = (BhRoomsGetFn) loadSym(dll, "bh_rooms_get", &missing);
    b.onPacket = (BhOnPacketFn) loadSym(dll, "bh_on_packet", &missing);
    b.nextSend = (BhNextSendFn) loadSym(dll, "bh_next_send", &missing);
    b.pollEvent = (BhPollEventFn) loadSym(dll, "bh_poll_event", &missing);
    b.version = (BhVersionFn) loadSym(dll, "bh_version", &missing);
    if (missing)
    {
        return 0;
    }
    {
        const char *base = getenv("GE_BEHOLDER_URL");   /* testing against another server */
        b.init(portRootPath("Data"), (base != NULL && base[0] != '\0') ? base : NULL);
    }
    b.ok = 1;
    netLog("beholder: online rooms on (client %s)", b.version());
    return 1;
}

/* ---- helpers ---------------------------------------------------------------------------- */

static void toBh(const NetAddress *a, BhSockaddr *out)
{
    memset(out, 0, sizeof(*out));
    out->family = 2;   /* AF_INET */
    out->port[0] = (u8) (a->port >> 8);
    out->port[1] = (u8) a->port;
    out->addr[0] = (u8) (a->ip >> 24);
    out->addr[1] = (u8) (a->ip >> 16);
    out->addr[2] = (u8) (a->ip >> 8);
    out->addr[3] = (u8) a->ip;
}

static NetAddress fromBh(const BhSockaddr *in)
{
    NetAddress a;
    a.ip = ((u32) in->addr[0] << 24) | ((u32) in->addr[1] << 16) | ((u32) in->addr[2] << 8) | in->addr[3];
    a.port = (u16) ((in->port[0] << 8) | in->port[1]);
    return a;
}

/* Beholder's version field takes 1-32 of [A-Za-z0-9.+-]; the build id has
 * '|', ':' and '_'. Its hash keeps "only identical builds play together". */
static const char *bhVersion(const char *build)
{
    static char out[24];
    u32 h = 2166136261u;
    const char *p;

    for (p = build; *p != '\0'; p++)
    {
        h = (h ^ (u8) *p) * 16777619u;
    }
    snprintf(out, sizeof(out), "gemp-%08x", (unsigned) h);
    return out;
}

/* JSON string value: at most cap-1 bytes, escapes reduced to plain characters */
static void jsonEscape(const char *in, char *out, s32 cap)
{
    s32 j = 0;
    for (; *in != '\0' && j < cap - 2; in++)
    {
        const unsigned char c = (unsigned char) *in;
        if (c < 0x20)
        {
            continue;
        }
        if (c == '"' || c == '\\')
        {
            out[j++] = '\\';
        }
        out[j++] = (char) c;
    }
    out[j] = '\0';
}

/* ---- host ------------------------------------------------------------------------------ */

/* "lan": the key the host's LAN adverts carry (8 hex digits), so a guest that
 * finds the room both ways lists it once (net_transport_lan.c). The server
 * allows it in goldeneyemp meta since beholder 5d3ea7e. */
static u32 sLanKey;

static void hostMeta(const char *mode, char *out, s32 cap)
{
    char m[32];
    jsonEscape(mode, m, sizeof(m));
    snprintf(out, (size_t) cap, "{\"mode\":\"%s\",\"level\":\"\",\"lan\":\"%08x\"}", m, (unsigned) sLanKey);
}

void netBhHostStart(const char *lobbyName, const char *build, s32 maxPlayers, u16 port, u32 lanKey)
{
    char meta[96];

    sLanKey = lanKey;

    if (!sPublish)
    {
        netLog("beholder: not listing \"%s\" online (LAN and address only)", lobbyName);
        return;
    }
    if (!netBhAvailable())
    {
        return;
    }
    hostMeta("lobby", meta, sizeof(meta));
    b.maxPlayers = maxPlayers;
    b.hosting = b.hostStart(BH_GAME, lobbyName, bhVersion(build), maxPlayers, meta, port) == 0;
    {   /* the close box and EXIT GAME end in exit(0): withdraw the room there,
         * or it stays listed until the server expires it (beholder e386600:
         * out of the list 30 s after the last check-in, gone at 60 s; the
         * library checks in every 1.5 s while hosting) */
        static s32 armed;
        if (b.hosting && !armed)
        {
            armed = 1;
            atexit(netBhHostStop);
        }
    }
    netLog("beholder: announcing \"%s\" (%s, port %u)%s", lobbyName, bhVersion(build), port,
           b.hosting ? "" : " - refused by the client library");
}

void netBhHostUpdate(s32 players, const char *mode)
{
    char meta[96];

    if (!b.ok || !b.hosting)
    {
        return;
    }
    if (mode != NULL)
    {
        hostMeta(mode, meta, sizeof(meta));
    }
    b.hostUpdate(players, (mode != NULL) ? meta : NULL);
}

void netBhHostStop(void)
{
    if (b.ok && b.hosting)
    {
        b.hostStop();
        b.hosting = 0;
        netLog("beholder: room withdrawn");
    }
}

/* ---- join ------------------------------------------------------------------------------- */

s32 netBhJoin(const char *roomId, const char *build, const char *name, u16 localPort)
{
    if (!netBhAvailable())
    {
        return 0;
    }
    netLog("beholder: joining room %s from port %u", roomId, localPort);
    return b.join(BH_GAME, roomId, bhVersion(build), name, localPort) == 0;
}

void netBhCancelJoin(void)
{
    if (b.ok)
    {
        b.cancelJoin();
    }
}

/* ---- rooms ------------------------------------------------------------------------------ */

void netBhRefresh(void)
{
    if (netBhAvailable())
    {
        b.roomsRefresh(BH_GAME);
    }
}

static const char *skipWs(const char *p)
{
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
    {
        p++;
    }
    return p;
}

/* p at an opening quote: copy the string (escapes reduced), return past it */
static const char *readString(const char *p, char *out, s32 cap)
{
    s32 j = 0;

    p++;
    while (*p != '\0' && *p != '"')
    {
        char c = *p++;
        if (c == '\\' && *p != '\0')
        {
            c = *p++;
            if (c == 'u')
            {   /* \uXXXX: not needed for ids; keep names readable */
                s32 k;
                for (k = 0; k < 4 && *p != '\0'; k++)
                {
                    p++;
                }
                c = '?';
            }
            else if (c == 'n' || c == 't' || c == 'r' || c == 'b' || c == 'f')
            {
                c = ' ';
            }
        }
        if (out != NULL && j < cap - 1)
        {
            out[j++] = c;
        }
    }
    if (out != NULL)
    {
        out[j] = '\0';
    }
    return (*p == '"') ? p + 1 : p;
}

/* skip one JSON value (any kind) */
static const char *skipValue(const char *p)
{
    s32 depth = 0;

    p = skipWs(p);
    do
    {
        if (*p == '\0')
        {
            return p;
        }
        if (*p == '"')
        {
            p = readString(p, NULL, 0);
            continue;
        }
        if (*p == '{' || *p == '[')
        {
            depth++;
        }
        else if (*p == '}' || *p == ']')
        {
            if (depth == 0)
            {
                return p;   /* the end of the enclosing container */
            }
            depth--;
        }
        else if (depth == 0 && *p == ',')
        {
            return p;
        }
        p++;
    } while (depth > 0 || (*p != ',' && *p != '}' && *p != ']' && *p != '\0'));
    return p;
}

s32 netBhRooms(const char *build, NetLobbyEntry *out, u32 *lanKeys, s32 cap)
{
    const char *want;
    const char *p;
    s32 n = 0;

    if (!b.ok)
    {
        return 0;
    }
    if (b.roomsGet(b.rooms, sizeof(b.rooms)) >= (s32) sizeof(b.rooms))
    {
        netLog("beholder: room list truncated");
    }
    want = bhVersion(build);
    p = strstr(b.rooms, "\"items\"");
    if (p == NULL || (p = strchr(p, '[')) == NULL)
    {
        return 0;
    }
    p++;
    for (;;)
    {
        char id[48] = "", name[NET_LOBBY_NAME_MAX + 1] = "", version[40] = "";
        s32 players = 0, capacity = 0;
        u32 lanKey = 0;

        p = skipWs(p);
        if (*p == ',')
        {
            p = skipWs(p + 1);
        }
        if (*p != '{')
        {
            break;
        }
        p++;
        for (;;)
        {
            char key[24];

            p = skipWs(p);
            if (*p == ',')
            {
                p = skipWs(p + 1);
            }
            if (*p != '"')
            {
                break;
            }
            p = readString(p, key, sizeof(key));
            p = skipWs(p);
            if (*p != ':')
            {
                break;
            }
            p = skipWs(p + 1);
            if (*p == '"' && strcmp(key, "id") == 0)              p = readString(p, id, sizeof(id));
            else if (*p == '"' && strcmp(key, "name") == 0)       p = readString(p, name, sizeof(name));
            else if (*p == '"' && strcmp(key, "version") == 0)    p = readString(p, version, sizeof(version));
            else if (strcmp(key, "players") == 0)                 { players = atoi(p); p = skipValue(p); }
            else if (strcmp(key, "capacity") == 0)                { capacity = atoi(p); p = skipValue(p); }
            else if (*p == '{' && strcmp(key, "meta") == 0)
            {   /* the host's LAN advert key, inside its meta */
                const char *end = skipValue(p);
                const char *k = strstr(p, "\"lan\"");
                if (k != NULL && k < end && (k = strchr(k + 5, '"')) != NULL && k < end)
                {
                    lanKey = (u32) strtoul(k + 1, NULL, 16);
                }
                p = end;
            }
            else                                                  p = skipValue(p);
        }
        if (*p != '}')
        {
            break;   /* malformed: keep what was read */
        }
        p++;
        if (id[0] == '\0' || strcmp(version, want) != 0)
        {
            continue;   /* another build: it could not join anyway */
        }
        if (n < cap)
        {
            NetLobbyEntry *e = &out[n++];
            memset(e, 0, sizeof(*e));
            snprintf(e->id, sizeof(e->id), NET_BH_ID_PREFIX "%s", id);
            snprintf(e->name, sizeof(e->name), "%s", name);
            snprintf(e->host, sizeof(e->host), "online");
            e->players = players;
            e->max = capacity;
            lanKeys[n - 1] = lanKey;
        }
    }
    return n;
}

/* ---- socket plumbing -------------------------------------------------------------------- */

s32 netBhOnPacket(const u8 *data, s32 len, const NetAddress *from)
{
    BhSockaddr sa;

    if (!b.ok)
    {
        return 0;
    }
    toBh(from, &sa);
    return b.onPacket(data, len, &sa) == 1;
}

void netBhFlush(NetSocket *sock)
{
    u8 buf[1500];
    BhSockaddr to;
    s32 guard, n;

    if (!b.ok)
    {
        return;
    }
    for (guard = 0; guard < 64 && (n = b.nextSend(buf, sizeof(buf), &to)) > 0; guard++)
    {
        const NetAddress a = fromBh(&to);
        netSocketSendTo(sock, &a, buf, n);
    }
}

s32 netBhPollEvent(NetBhEvent *out)
{
    BhEvent e;

    if (!b.ok || !b.pollEvent(&e))
    {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    out->type = (NetBhEventType) e.kind;
    out->addr = fromBh(&e.addr);
    snprintf(out->text, sizeof(out->text), "%s", e.text);
    snprintf(out->name, sizeof(out->name), "%s", e.name);
    return 1;
}

#else /* no client library for this platform yet: LAN and addresses only */

s32 netBhAvailable(void) { return 0; }
void netBhHostStart(const char *lobbyName, const char *build, s32 maxPlayers, u16 port, u32 lanKey)
{
    (void) lobbyName; (void) build; (void) maxPlayers; (void) port; (void) lanKey;
}
void netBhHostUpdate(s32 players, const char *mode) { (void) players; (void) mode; }
void netBhHostStop(void) {}
s32 netBhJoin(const char *roomId, const char *build, const char *name, u16 localPort)
{
    (void) roomId; (void) build; (void) name; (void) localPort;
    return 0;
}
void netBhCancelJoin(void) {}
void netBhRefresh(void) {}
s32 netBhRooms(const char *build, NetLobbyEntry *out, u32 *lanKeys, s32 cap) { (void) build; (void) out; (void) lanKeys; (void) cap; return 0; }
s32 netBhOnPacket(const u8 *data, s32 len, const NetAddress *from) { (void) data; (void) len; (void) from; return 0; }
void netBhFlush(NetSocket *sock) { (void) sock; }
s32 netBhPollEvent(NetBhEvent *out) { (void) out; return 0; }

#endif
