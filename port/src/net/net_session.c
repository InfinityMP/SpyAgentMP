/**
 * net_session.c - the lobby (see net_session.h).
 *
 * Messages owned here (reliable channel):
 *   NET_MSG_LOBBY_STATE  host -> all   u8 count, count x { u32 peer, u8 slot, u8 ready }
 *   NET_MSG_READY        guest -> host u8 ready
 *   NET_MSG_CHAT         any -> all    string text
 *   NET_MSG_NAME         any -> all    string name: the sender's own, when it
 *                                      changes (and to whoever joins)
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "net_session.h"
#include "net_core.h"
#include "net_message.h"

#define NOTICE_QUEUE_LEN 8

typedef enum PendingRequest
{
    PENDING_NONE = 0,
    PENDING_HOST,
    PENDING_JOIN,
    PENDING_LIST
} PendingRequest;

static struct
{
    NetSessionState state;
    s32 self;
    s32 host;
    char lobbyId[NET_LOBBY_ID_MAX + 1];
    char lobbyName[NET_LOBBY_NAME_MAX + 1];
    char name[NET_NAME_MAX + 1];
    NetMember members[NET_MAX_PLAYERS];
    char chat[NET_CHAT_LINES][NET_CHAT_MAX];
    s32 chatCount;
    char status[96];
    PendingRequest pending;
    char pendingArg[NET_LOBBY_ID_MAX + 1];
    NetLobbyEntry lobbies[NET_LOBBY_LIST_MAX];
    s32 lobbyCount;
    s32 lobbyListVersion;   /* +1 per lobby list received */
    s32 statusVersion;      /* +1 per status message */
    u8 settings[NET_SETTINGS_MAX];   /* the host's, opaque */
    s32 settingsLen;
    s32 settingsVersion;    /* +1 per change */
    s32 memberStateVersion; /* +1 per change to any member's state */
    NetNotice notices[NOTICE_QUEUE_LEN];
    s32 noticeHead;
    s32 noticeCount;
} s;

static void pushNotice(NetNoticeType type, s32 slot, const char *name, const char *text)
{
    NetNotice *n;

    if (s.noticeCount >= NOTICE_QUEUE_LEN)
    {   /* nobody is reading them: keep the newest */
        s.noticeHead = (s.noticeHead + 1) % NOTICE_QUEUE_LEN;
        s.noticeCount--;
    }
    n = &s.notices[(s.noticeHead + s.noticeCount) % NOTICE_QUEUE_LEN];
    memset(n, 0, sizeof(*n));
    n->type = type;
    n->slot = slot;
    snprintf(n->name, sizeof(n->name), "%s", (name != NULL) ? name : "");
    snprintf(n->text, sizeof(n->text), "%s", (text != NULL) ? text : "");
    s.noticeCount++;
}

s32 netSessionPollNotice(NetNotice *out)
{
    if (s.noticeCount == 0)
    {
        return 0;
    }
    *out = s.notices[s.noticeHead];
    s.noticeHead = (s.noticeHead + 1) % NOTICE_QUEUE_LEN;
    s.noticeCount--;
    return 1;
}

/* ---- members -------------------------------------------------------------------- */

static NetMember *findMember(s32 peer)
{
    s32 i;
    for (i = 0; i < NET_MAX_PLAYERS; i++)
    {
        if (peer != 0 && s.members[i].id == peer)
        {
            return &s.members[i];
        }
    }
    return NULL;
}

static NetMember *addMember(s32 peer, const char *name)
{
    NetMember *m = findMember(peer);
    s32 i;

    for (i = 0; m == NULL && i < NET_MAX_PLAYERS; i++)
    {
        if (s.members[i].id == 0)
        {
            m = &s.members[i];
            memset(m, 0, sizeof(*m));
            m->id = peer;
            m->slot = -1;
            m->rtt = -1;
            m->link = NET_LINK_CONNECTING;
        }
    }
    if (m != NULL)
    {
        snprintf(m->name, sizeof(m->name), "%s", name);
    }
    return m;
}

static void clearLobby(void)
{
    memset(s.members, 0, sizeof(s.members));
    s.lobbyId[0] = '\0';
    s.lobbyName[0] = '\0';
    s.host = 0;
    s.chatCount = 0;
    s.settingsLen = 0;
    s.settingsVersion++;
}

/* this machine -> everyone: what it published about itself */
static void sendMemberState(void)
{
    const NetMember *me = findMember(s.self);
    u8 buf[NET_MEMBER_STATE_MAX + 4];
    NetWriter w;

    if (me == NULL || me->stateLen <= 0)
    {
        return;
    }
    netWriterInit(&w, buf, sizeof(buf));
    netWriteU8(&w, NET_MSG_MEMBER_STATE);
    netWriteU8(&w, (u8) me->stateLen);
    netWriteBytes(&w, me->state, me->stateLen);
    netCoreSend(0, NET_CH_RELIABLE, &w);
}

/* host -> peer (0 = everyone): the settings in force */
static void sendSettings(s32 peer)
{
    static u8 buf[NET_SETTINGS_MAX + 8];
    NetWriter w;

    if (!netSessionIsHost() || s.settingsLen <= 0)
    {
        return;
    }
    netWriterInit(&w, buf, sizeof(buf));
    netWriteU8(&w, NET_MSG_SETTINGS);
    netWriteU16(&w, (u16) s.settingsLen);
    netWriteBytes(&w, s.settings, s.settingsLen);
    netCoreSend(peer, NET_CH_RELIABLE, &w);
}

static void addChatLine(const char *who, const char *text)
{
    char *line = s.chat[s.chatCount % NET_CHAT_LINES];
    snprintf(line, NET_CHAT_MAX, "%s: %s", who, text);
    s.chatCount++;
    netLog("chat %s", line);
}

/* host: every member without a slot gets the lowest free one (host = slot 0) */
static void assignSlots(void)
{
    s32 i, slot;

    for (i = 0; i < NET_MAX_PLAYERS; i++)
    {
        NetMember *m = &s.members[i];
        if (m->id == 0 || m->slot >= 0)
        {
            continue;
        }
        for (slot = (m->id == s.host) ? 0 : 1; slot < NET_MAX_PLAYERS; slot++)
        {
            if (netSessionPeerInSlot(slot) == 0)
            {
                m->slot = slot;
                break;
            }
        }
    }
}

/* host -> everyone: the authoritative lobby state; also what the lobby list shows */
static void publishLobbyState(void)
{
    u8 buf[2 + NET_MAX_PLAYERS * 6];
    NetWriter w;
    s32 i;

    if (!netSessionIsHost())
    {
        return;
    }
    assignSlots();
    netWriterInit(&w, buf, sizeof(buf));
    netWriteU8(&w, NET_MSG_LOBBY_STATE);
    netWriteU8(&w, (u8) netSessionMemberCount());
    for (i = 0; i < NET_MAX_PLAYERS; i++)
    {
        const NetMember *m = &s.members[i];
        if (m->id != 0)
        {
            netWriteU32(&w, (u32) m->id);
            netWriteU8(&w, (u8) m->slot);
            netWriteU8(&w, (u8) m->ready);
        }
    }
    netCoreSend(0, NET_CH_RELIABLE, &w);
    netCoreTransport()->advertise(netSessionMemberCount(), NET_MAX_PLAYERS);
    sendSettings(0);   /* whoever just joined needs them too */
}

/* ---- requests ------------------------------------------------------------------------ */

/* this machine -> `peer` (0 = everyone): our name */
static void sendName(s32 peer)
{
    u8 buf[NET_NAME_MAX + 4];
    NetWriter w;

    if (s.state != NET_SESSION_LOBBY)
    {
        return;
    }
    netWriterInit(&w, buf, sizeof(buf));
    netWriteU8(&w, NET_MSG_NAME);
    netWriteString(&w, netSessionName());
    netCoreSend(peer, NET_CH_RELIABLE, &w);
}

/* a name as the lobby shows it: printable, no '|' (the lobby list's separator) */
static void cleanName(const char *in, char *out)
{
    s32 i, j = 0;

    for (i = 0; in[i] != '\0' && j < NET_NAME_MAX; i++)
    {
        if ((unsigned char) in[i] >= ' ' && (unsigned char) in[i] < 0x7F && in[i] != '|')
        {
            out[j++] = in[i];
        }
    }
    out[j] = '\0';
}

/* GE_NETNAME pins this machine's online name: a host app that knows who the
 * player is (a launcher passing its account name) sets it, and profile
 * renames then leave the online name alone. */
static const char *pinnedName(void)
{
    const char *e = getenv("GE_NETNAME");

    return (e != NULL && e[0] != '\0') ? e : NULL;
}

void netSessionSetName(const char *name)
{
    char clean[NET_NAME_MAX + 1];
    NetMember *me;

    if (pinnedName() != NULL)
    {
        name = pinnedName();
    }
    cleanName(name, clean);
    if (strcmp(clean, s.name) == 0)
    {
        return;
    }
    snprintf(s.name, sizeof(s.name), "%s", clean);
    me = findMember(s.self);
    if (s.state == NET_SESSION_LOBBY && me != NULL)
    {   /* in a lobby already: everyone sees the new name */
        snprintf(me->name, sizeof(me->name), "%s", netSessionName());
        sendName(0);
        netLog("you are now %s", netSessionName());
    }
}

const char *netSessionName(void)
{
    if (s.name[0] == '\0' && pinnedName() != NULL)
    {
        cleanName(pinnedName(), s.name);
    }
    return (s.name[0] != '\0') ? s.name : "Agent";
}

/* the transport is (re)opened for every request; the request itself is sent
 * when it reports NET_EV_READY */
static void openFor(PendingRequest what, const char *arg)
{
    s.pending = what;
    snprintf(s.pendingArg, sizeof(s.pendingArg), "%s", (arg != NULL) ? arg : "");
    s.state = NET_SESSION_OPENING;
    netCoreTransport()->open(netCoreBuildId(), netSessionName());
}

void netSessionHost(const char *lobbyName)
{
    openFor(PENDING_HOST, lobbyName);
}

void netSessionJoin(const char *lobbyId)
{
    openFor(PENDING_JOIN, lobbyId);
}

void netSessionList(void)
{
    openFor(PENDING_LIST, NULL);
}

void netSessionLeave(void)
{
    if (s.state == NET_SESSION_LOBBY || s.state == NET_SESSION_OPENING)
    {
        netCoreTransport()->leave();
    }
    clearLobby();
    s.pending = PENDING_NONE;
    s.state = NET_SESSION_IDLE;
}

void netSessionSetReady(s32 ready)
{
    NetMember *me = findMember(s.self);

    if (s.state != NET_SESSION_LOBBY || me == NULL)
    {
        return;
    }
    me->ready = ready != 0;
    if (netSessionIsHost())
    {
        publishLobbyState();
    }
    else
    {
        u8 buf[2];
        NetWriter w;
        netWriterInit(&w, buf, sizeof(buf));
        netWriteU8(&w, NET_MSG_READY);
        netWriteU8(&w, (u8) me->ready);
        netCoreSend(s.host, NET_CH_RELIABLE, &w);
    }
}

void netSessionSay(const char *text)
{
    u8 buf[NET_CHAT_MAX + 2];
    char line[NET_CHAT_MAX];
    NetWriter w;

    if (s.state != NET_SESSION_LOBBY || text == NULL || text[0] == '\0')
    {
        return;
    }
    /* leave room for "name: " in every receiver's line */
    snprintf(line, (size_t) (NET_CHAT_MAX - NET_NAME_MAX - 2), "%s", text);
    netWriterInit(&w, buf, sizeof(buf));
    netWriteU8(&w, NET_MSG_CHAT);
    netWriteString(&w, line);
    netCoreSend(0, NET_CH_RELIABLE, &w);
    addChatLine(netSessionName(), line);
}

/* ---- state ------------------------------------------------------------------------------ */

NetSessionState netSessionState(void)  { return s.state; }
s32 netSessionSelf(void)               { return s.self; }
s32 netSessionHostPeer(void)           { return s.host; }
const char *netSessionLobbyId(void)    { return s.lobbyId; }
const char *netSessionLobbyName(void)  { return s.lobbyName; }
const char *netSessionStatus(void)     { return s.status; }

s32 netSessionIsHost(void)
{
    return s.state == NET_SESSION_LOBBY && s.self != 0 && s.self == s.host;
}

void netSessionSetStatus(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(s.status, sizeof(s.status), fmt, ap);
    va_end(ap);
    s.statusVersion++;
    netLog("%s", s.status);
}

s32 netSessionStatusVersion(void)
{
    return s.statusVersion;
}

void netSessionPublishSettings(const u8 *data, s32 len)
{
    if (!netSessionIsHost() || len < 0 || len > NET_SETTINGS_MAX)
    {
        return;
    }
    memcpy(s.settings, data, (size_t) len);
    s.settingsLen = len;
    s.settingsVersion++;
    sendSettings(0);
}

const u8 *netSessionSettings(s32 *len)
{
    *len = s.settingsLen;
    return s.settings;
}

s32 netSessionSettingsVersion(void)
{
    return s.settingsVersion;
}

void netSessionPublishMemberState(const u8 *data, s32 len)
{
    NetMember *me = findMember(s.self);

    if (s.state != NET_SESSION_LOBBY || me == NULL || len < 0 || len > NET_MEMBER_STATE_MAX)
    {
        return;
    }
    if (len == me->stateLen && memcmp(me->state, data, (size_t) len) == 0)
    {
        return;
    }
    memcpy(me->state, data, (size_t) len);
    me->stateLen = len;
    s.memberStateVersion++;
    sendMemberState();
}

s32 netSessionMemberStateVersion(void)
{
    return s.memberStateVersion;
}

static void onMemberState(s32 from, NetReader *r)
{
    NetMember *m = findMember(from);
    const s32 len = netReadU8(r);
    u8 state[NET_MEMBER_STATE_MAX];

    if (m == NULL || from == s.self || len > NET_MEMBER_STATE_MAX)
    {
        return;
    }
    netReadBytes(r, state, len);
    if (!r->failed)
    {
        memcpy(m->state, state, (size_t) len);
        m->stateLen = len;
        s.memberStateVersion++;
    }
}

static void onSettings(s32 from, NetReader *r)
{
    const s32 len = netReadU16(r);

    if (from != s.host || netSessionIsHost() || len > NET_SETTINGS_MAX)
    {
        return;
    }
    netReadBytes(r, s.settings, len);
    if (!r->failed)
    {
        s.settingsLen = len;
        s.settingsVersion++;
    }
}

s32 netSessionLobbyListVersion(void)
{
    return s.lobbyListVersion;
}

s32 netSessionMemberCount(void)
{
    s32 i, n = 0;
    for (i = 0; i < NET_MAX_PLAYERS; i++)
    {
        n += s.members[i].id != 0;
    }
    return n;
}

const NetMember *netSessionMember(s32 peer)
{
    return findMember(peer);
}

const NetMember *netSessionMemberInSlot(s32 slot)
{
    s32 i;
    for (i = 0; i < NET_MAX_PLAYERS; i++)
    {
        if (s.members[i].id != 0 && s.members[i].slot == slot)
        {
            return &s.members[i];
        }
    }
    return NULL;
}

s32 netSessionPeerInSlot(s32 slot)
{
    const NetMember *m = netSessionMemberInSlot(slot);
    return (m != NULL) ? m->id : 0;
}

s32 netSessionSlotOfPeer(s32 peer)
{
    const NetMember *m = findMember(peer);
    return (m != NULL) ? m->slot : -1;
}

s32 netSessionLocalSlot(void)
{
    return netSessionSlotOfPeer(s.self);
}

s32 netSessionReady(void)
{
    const NetMember *me = findMember(s.self);
    return me != NULL && me->ready;
}

s32 netSessionAllGuestsReady(void)
{
    s32 i;
    for (i = 0; i < NET_MAX_PLAYERS; i++)
    {
        const NetMember *m = &s.members[i];
        if (m->id != 0 && m->id != s.host && !m->ready)
        {
            return 0;
        }
    }
    return netSessionMemberCount() >= 2;
}

s32 netSessionChatCount(void)   /* every line so far: a change means new lines */
{
    return s.chatCount;
}

const char *netSessionChatLine(s32 newestFirst)
{
    if (newestFirst < 0 || newestFirst >= NET_CHAT_LINES || newestFirst >= s.chatCount)
    {
        return NULL;
    }
    return s.chat[(s.chatCount - 1 - newestFirst) % NET_CHAT_LINES];
}

s32 netSessionLobbyCount(void)
{
    return s.lobbyCount;
}

const NetLobbyEntry *netSessionLobby(s32 i)
{
    return (i >= 0 && i < s.lobbyCount) ? &s.lobbies[i] : NULL;
}

/* ---- transport events ----------------------------------------------------------------- */

static void onReady(void)
{
    const NetTransport *t = netCoreTransport();
    const PendingRequest what = s.pending;

    s.pending = PENDING_NONE;
    switch (what)
    {
        case PENDING_HOST:
            t->host(s.pendingArg[0] != '\0' ? s.pendingArg : netSessionName(), NET_MAX_PLAYERS);
            break;
        case PENDING_JOIN:
            t->join(s.pendingArg);
            break;
        case PENDING_LIST:
            s.state = NET_SESSION_IDLE;
            t->list();
            break;
        default:
            s.state = NET_SESSION_IDLE;
            break;
    }
}

static void onJoined(const NetEvent *e)
{
    NetMember *self;

    clearLobby();
    snprintf(s.lobbyId, sizeof(s.lobbyId), "%s", e->lobbyId);
    snprintf(s.lobbyName, sizeof(s.lobbyName), "%s", e->text);
    s.self = e->self;
    s.host = e->host;
    s.state = NET_SESSION_LOBBY;
    self = addMember(s.self, netSessionName());
    if (self != NULL)
    {
        self->link = NET_LINK_SELF;
        self->rtt = 0;
    }
    netSessionSetStatus(netSessionIsHost() ? "hosting lobby %s" : "joined lobby %s", s.lobbyId);
    publishLobbyState();
}

void netSessionOnEvent(const NetEvent *e)
{
    NetMember *m;

    switch (e->type)
    {
        case NET_EV_READY:
            onReady();
            break;
        case NET_EV_LOBBY_LIST:
        {
            s32 i;
            s.lobbyCount = (e->lobbyCount < NET_LOBBY_LIST_MAX) ? e->lobbyCount : NET_LOBBY_LIST_MAX;
            for (i = 0; i < s.lobbyCount; i++)
            {
                s.lobbies[i] = e->lobbies[i];
                netLog("  %s  %d/%d  %s (host %s)", s.lobbies[i].id, (int) s.lobbies[i].players,
                       (int) s.lobbies[i].max, s.lobbies[i].name, s.lobbies[i].host);
            }
            netLog("%d lobby(ies) open", (int) s.lobbyCount);
            s.lobbyListVersion++;
            break;
        }
        case NET_EV_JOINED:
            onJoined(e);
            break;
        case NET_EV_PEER_PRESENT:
        case NET_EV_PEER_JOINED:
            if (addMember(e->peer, e->text) != NULL)
            {
                if (e->type == NET_EV_PEER_JOINED)
                {
                    netSessionSetStatus("%s joined", e->text);
                }
                publishLobbyState();
                sendMemberState();   /* the newcomer learns our choices too */
                sendName(e->peer);   /* and our name as it is now, not as we joined */
            }
            break;
        case NET_EV_PEER_LEFT:
            m = findMember(e->peer);
            if (m != NULL)
            {
                netSessionSetStatus("%s left", m->name);
                pushNotice(NET_NOTICE_PLAYER_LEFT, m->slot, m->name, NULL);
                memset(m, 0, sizeof(*m));
                publishLobbyState();
            }
            break;
        case NET_EV_LINK:
            m = findMember(e->peer);
            if (m != NULL)
            {
                m->link = (NetLinkKind) e->value;
                netLog("link to %s is %s", m->name,
                       (e->value == NET_LINK_DIRECT) ? "direct" : (e->value == NET_LINK_RELAYED) ? "relayed" : "connecting");
            }
            break;
        case NET_EV_RTT:
            m = findMember(e->peer);
            if (m != NULL)
            {
                m->rtt = e->value;
            }
            break;
        case NET_EV_CLOSED:
            if (s.state == NET_SESSION_LOBBY)
            {   /* not after our own Leave: only a lobby taken from us is news */
                pushNotice(NET_NOTICE_ROOM_CLOSED, -1, NULL, e->text);
            }
            clearLobby();
            s.state = NET_SESSION_IDLE;
            netSessionSetStatus("lobby closed: %s", e->text);
            break;
        case NET_EV_ERROR:
            if (s.state == NET_SESSION_OPENING)
            {
                s.state = NET_SESSION_IDLE;
            }
            s.pending = PENDING_NONE;
            netSessionSetStatus("%s", e->text);
            break;
        default:
            break;
    }
}

/* ---- messages ----------------------------------------------------------------------- */

static void onLobbyState(s32 from, NetReader *r)
{
    s32 i, count;

    if (from != s.host)
    {
        return;
    }
    count = netReadU8(r);
    for (i = 0; i < count && !r->failed; i++)
    {
        const s32 peer = (s32) netReadU32(r);
        const s32 slot = netReadU8(r);
        const s32 ready = netReadU8(r);
        NetMember *m = findMember(peer);

        if (m == NULL && peer == s.self)
        {
            m = addMember(peer, netSessionName());
        }
        if (m != NULL && !r->failed)
        {
            m->slot = (slot == 0xFF) ? -1 : slot;
            m->ready = ready != 0;
        }
    }
}

void netSessionOnMessage(s32 from, u8 type, NetReader *r)
{
    switch (type)
    {
        case NET_MSG_LOBBY_STATE:
            onLobbyState(from, r);
            break;
        case NET_MSG_SETTINGS:
            onSettings(from, r);
            break;
        case NET_MSG_MEMBER_STATE:
            onMemberState(from, r);
            break;
        case NET_MSG_READY:
            if (netSessionIsHost())
            {
                NetMember *m = findMember(from);
                const s32 ready = netReadU8(r);
                if (m != NULL && !r->failed)
                {
                    m->ready = ready != 0;
                    publishLobbyState();
                }
            }
            break;
        case NET_MSG_NAME:
        {
            char raw[NET_NAME_MAX + 1];
            NetMember *m = findMember(from);

            netReadString(r, raw, sizeof(raw));
            if (m != NULL && from != s.self && !r->failed)
            {
                char clean[NET_NAME_MAX + 1];

                cleanName(raw, clean);
                if (clean[0] != '\0' && strcmp(clean, m->name) != 0)
                {
                    netLog("%s is now %s", m->name, clean);
                    snprintf(m->name, sizeof(m->name), "%s", clean);
                }
            }
            break;
        }
        case NET_MSG_CHAT:
        {
            char text[NET_CHAT_MAX];
            const NetMember *m = findMember(from);
            netReadString(r, text, sizeof(text));
            if (!r->failed)
            {
                addChatLine((m != NULL) ? m->name : "?", text);
            }
            break;
        }
        default:
            break;
    }
}
