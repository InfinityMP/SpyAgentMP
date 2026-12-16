// System Link over the internet (syslink.h).
//
// GoldenEye's System Link is a LAN game: a broadcast on UDP 1001 finds matches, then every player sends to every other
// one on UDP 1000. The game hands each packet to this transport (GeSyslinkTransport) instead of its LAN while the
// player is in an online match, and this file carries it:
//
//   * a seat on the player's Infinity server gives a ticket (seatapi), which the server's matches service takes
//     (rust/syslink: rooms of four, and the signalling below);
//   * in a room, each member has a slot (1-4) and the game sees it at the virtual address 10.88.0.<slot>;
//   * between every two members, one ICE connection (libjuice): direct when the routers between them allow it, else
//     through the server's TURN relay. The lower slot offers, the higher answers; descriptions and candidates go
//     through the service (POST signal, GET events);
//   * a packet on a connection is [to port, from port] (2 bytes each, big-endian) and the game's bytes.
//
// Threads: the control thread keeps the seat, runs the page's commands, lists the rooms, sends the candidates libjuice
// finds, and watches the connections; the events thread long-polls the room's events. The game's threads call the
// transport (send, never blocking), libjuice's thread delivers what arrives.
#include "syslink.h"

#include "mod.h"
#include "plat.h"
#include "plat_http.h"
#include "seatapi.h"
#include "online/core.h"
#include "online/nx_json.h"

#include <juice/juice.h>

#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VNET 0x0A580000u            // 10.88.0.0: slot N is 10.88.0.N
#define BROADCAST 0xFFFFFFFFu
enum {
    HEADER = 4,                     // to port, from port
    PACKET_MAX = 1400,              // the game's packets are far smaller
    LIST_EVERY_MS = 3000,
    WATCH_MS = 2000,                // the page asked within this: it still shows the matches
    CONNECT_MS = 25000,             // an offer not connected by then is made again
    EVENTS_WAIT_S = 10,
    EVENTS_CAP = 160 * 1024,
    ANSWER_CAP = 16 * 1024,
    QUEUE_MAX = 64,
    LINE_MAX = 300,
};

static const GePluginApi *g_api;
static GePlugin *g_self;
static atomic_int g_stop;
static PlatThread *g_ctl, *g_events;
static PlatEvent *g_wake;           // the control thread: a command, a candidate, a state change
static PlatEvent *g_ev_wake;        // the events thread: a room was entered
static int g_force_relay;           // SPYMP_SYSLINK_RELAY=1: only relayed paths (to test the TURN relay)

// ---- the state the page sees, and what the threads share (g_lock)
static PlatLock g_lock = PLAT_LOCK_INIT;
static SyslinkView g_view;
static char g_ticket[600];          // the seat's ticket: the service's bearer
static char g_service[256];         // the matches service's base URL
static uint64_t g_list_at;          // when the rooms were last listed

static atomic_int g_cmd;            // CMD_*
static atomic_uint g_cmd_room;
static atomic_ullong g_watch_until;
static atomic_int g_ticket_bad;     // the service refused the ticket: the seat is asked for a new one
enum { CMD_NONE, CMD_HOST, CMD_JOIN, CMD_LEAVE };

// ---- the TURN relay the service names (g_lock)
static char g_turn_host[128], g_turn_user[64], g_turn_pass[64];
static int g_turn_port;

// ---- peers, by slot (1-4). The agent pointer under g_plock: shared to send, exclusive to make or end one.
typedef struct {
    juice_agent_t *agent;
    uint32_t gen;                   // counts the agents this slot had: what a callback or queued line belongs to
    int offerer;
    uint64_t started;
    atomic_int state;               // juice_state_t of the agent of gen
    int link;                       // SYSLINK_LINK_*
    char name[SYSLINK_NAME_MAX + 1];
} Peer;
static PlatLock g_plock = PLAT_LOCK_INIT;
static Peer g_peers[SYSLINK_SLOTS + 1];
static atomic_int g_my_slot;        // 0: in no room (the transport is inactive)

// ---- candidates libjuice found, for the control thread to send (g_qlock)
typedef struct {
    int slot;
    uint32_t gen;
    char line[LINE_MAX];
} QueuedLine;
static PlatLock g_qlock = PLAT_LOCK_INIT;
static QueuedLine g_queue[QUEUE_MAX];
static int g_queued;

static void *tag_of(int slot, uint32_t gen) { return (void *)(uintptr_t)((gen << 3) | (uint32_t)slot); }
static int slot_of(void *tag) { return (int)((uintptr_t)tag & 7u); }
static uint32_t gen_of(void *tag) { return (uint32_t)((uintptr_t)tag >> 3); }

static void set_note(int state, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void set_note(int state, const char *fmt, ...) {
    char note[sizeof g_view.note];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(note, sizeof note, fmt, ap);
    va_end(ap);
    plat_lock(&g_lock);
    g_view.state = state;
    snprintf(g_view.note, sizeof g_view.note, "%s", note);
    plat_unlock(&g_lock);
}

// ---- the service's calls
static int service_call(const char *method, const char *path, const char *json, char *out, size_t cap, int timeout_ms) {
    char url[384], ticket[sizeof g_ticket];
    plat_lock_shared(&g_lock);
    snprintf(url, sizeof url, "%s%s", g_service, path);
    snprintf(ticket, sizeof ticket, "%s", g_ticket);
    plat_unlock_shared(&g_lock);
    if (!ticket[0]) return 0;
    PlatHttpResult r = plat_http(method, url, ticket, json, out, cap, timeout_ms);
    if (r.status == 401) atomic_store(&g_ticket_bad, 1);
    if (r.status == 0) mod_log("syslink: %s %s: no answer (%s)", method, path, plat_http_error());
    return r.status;
}

static void send_signal(int to, const char *data) {
    size_t n = strlen(data) * 2 + 64;
    char *esc = malloc(n), *body = malloc(n + 32), answer[512];
    if (esc && body && nxj_escape(data, esc, n)) {
        snprintf(body, n + 32, "{\"to\":%d,\"data\":\"%s\"}", to, esc);
        int st = service_call("POST", "/syslink/v1/signal", body, answer, sizeof answer, 10000);
        if (st != 204) mod_log("syslink: a signal to slot %d was refused (%d)", to, st);
    }
    free(esc), free(body);
}

// ---- libjuice's callbacks (its thread): quick, no HTTP, no g_plock
static void cb_state(juice_agent_t *agent, juice_state_t state, void *tag) {
    (void)agent;
    Peer *p = &g_peers[slot_of(tag)];
    if (p->gen != gen_of(tag)) return;
    atomic_store(&p->state, (int)state);
    plat_event_set(g_wake);
}

static void queue_line(void *tag, const char *line) {
    plat_lock(&g_qlock);
    if (g_queued < QUEUE_MAX) {
        QueuedLine *q = &g_queue[g_queued++];
        q->slot = slot_of(tag), q->gen = gen_of(tag);
        snprintf(q->line, sizeof q->line, "%s", line);
    }
    plat_unlock(&g_qlock);
    plat_event_set(g_wake);
}

static void cb_candidate(juice_agent_t *agent, const char *sdp, void *tag) {
    (void)agent;
    if (g_force_relay && !strstr(sdp, " typ relay")) return;
    queue_line(tag, sdp);
}

static void cb_gathered(juice_agent_t *agent, void *tag) {
    (void)agent;
    queue_line(tag, "done");
}

static void cb_recv(juice_agent_t *agent, const char *data, size_t size, void *tag) {
    (void)agent;
    if (size <= HEADER || size > PACKET_MAX + HEADER) return;
    const uint8_t *b = (const uint8_t *)data;
    const uint16_t to_port = (uint16_t)(b[0] << 8 | b[1]), from_port = (uint16_t)(b[2] << 8 | b[3]);
    g_api->syslink_deliver(to_port, VNET | (uint32_t)slot_of(tag), from_port, b + HEADER, (uint32_t)(size - HEADER));
}

static void juice_log(juice_log_level_t level, const char *message) {
    mod_log("syslink: libjuice %s: %s", level >= JUICE_LOG_LEVEL_ERROR ? "error" : level == JUICE_LOG_LEVEL_WARN ? "warning" : "info", message);
}

// ---- peers (the control and events threads)
// Under g_plock (exclusive).
static void peer_end_locked(int slot) {
    Peer *p = &g_peers[slot];
    if (p->agent) juice_destroy(p->agent);
    p->agent = NULL;
    p->gen++;
    p->link = SYSLINK_LINK_NONE;
    atomic_store(&p->state, JUICE_STATE_DISCONNECTED);
}

static void peers_end_all(void) {
    plat_lock(&g_plock);
    for (int s = 1; s <= SYSLINK_SLOTS; s++) peer_end_locked(s), g_peers[s].name[0] = 0;
    plat_unlock(&g_plock);
}

// A new agent for slot, with the TURN relay when the service named one. Under g_plock.
static juice_agent_t *peer_new_locked(int slot, int offerer) {
    peer_end_locked(slot);
    Peer *p = &g_peers[slot];
    char host[sizeof g_turn_host], user[sizeof g_turn_user], pass[sizeof g_turn_pass];
    int port;
    plat_lock_shared(&g_lock);
    snprintf(host, sizeof host, "%s", g_turn_host);
    snprintf(user, sizeof user, "%s", g_turn_user);
    snprintf(pass, sizeof pass, "%s", g_turn_pass);
    port = g_turn_port;
    plat_unlock_shared(&g_lock);
    juice_turn_server_t turn = {.host = host, .username = user, .password = pass, .port = (uint16_t)port};
    juice_config_t cfg = {
        .concurrency_mode = JUICE_CONCURRENCY_MODE_POLL,
        .stun_server_host = host[0] ? host : NULL,
        .stun_server_port = (uint16_t)port,
        .turn_servers = host[0] ? &turn : NULL,
        .turn_servers_count = host[0] ? 1 : 0,
        .cb_state_changed = cb_state,
        .cb_candidate = cb_candidate,
        .cb_gathering_done = cb_gathered,
        .cb_recv = cb_recv,
        .user_ptr = tag_of(slot, p->gen),
    };
    p->agent = juice_create(&cfg);
    p->offerer = offerer;
    p->started = plat_ms();
    p->link = SYSLINK_LINK_CONNECTING;
    atomic_store(&p->state, JUICE_STATE_DISCONNECTED);
    if (!p->agent) mod_log("syslink: no ICE agent for slot %d", slot);
    return p->agent;
}

// Gathering starts once the description is with the other side, so no candidate reaches it before.
static void peer_gather(int slot, juice_agent_t *agent) {
    plat_lock(&g_plock);
    if (g_peers[slot].agent == agent) juice_gather_candidates(agent);
    plat_unlock(&g_plock);
}

static void peer_offer(int slot) {
    char sdp[JUICE_MAX_SDP_STRING_LEN] = "o\n";
    plat_lock(&g_plock);
    juice_agent_t *a = peer_new_locked(slot, 1);
    if (a) juice_get_local_description(a, sdp + 2, sizeof sdp - 2);
    plat_unlock(&g_plock);
    if (!a) return;
    mod_log("syslink: offering a connection to slot %d (%s)", slot, g_peers[slot].name);
    send_signal(slot, sdp);
    peer_gather(slot, a);
}

static void peer_answer(int slot, const char *offer) {
    char sdp[JUICE_MAX_SDP_STRING_LEN] = "a\n";
    plat_lock(&g_plock);
    juice_agent_t *a = peer_new_locked(slot, 0);
    if (a && juice_set_remote_description(a, offer) == JUICE_ERR_SUCCESS) juice_get_local_description(a, sdp + 2, sizeof sdp - 2);
    else if (a) peer_end_locked(slot), a = NULL;
    plat_unlock(&g_plock);
    if (!a) return;
    mod_log("syslink: answering slot %d (%s)", slot, g_peers[slot].name);
    send_signal(slot, sdp);
    peer_gather(slot, a);
}

// A signal from slot: "o\n<sdp>" an offer, "a\n<sdp>" its answer, "c\n<candidate>\n...\ndone" candidates.
static void on_signal(int from, const char *data) {
    if (from < 1 || from > SYSLINK_SLOTS || from == atomic_load(&g_my_slot)) return;
    if (!strncmp(data, "o\n", 2)) {
        peer_answer(from, data + 2);
        return;
    }
    plat_lock(&g_plock);
    juice_agent_t *a = g_peers[from].agent;
    if (a && !strncmp(data, "a\n", 2) && g_peers[from].offerer) {
        juice_set_remote_description(a, data + 2);
    } else if (a && !strncmp(data, "c\n", 2)) {
        for (const char *s = data + 2; *s;) {
            const char *e = strchr(s, '\n');
            size_t n = e ? (size_t)(e - s) : strlen(s);
            char line[LINE_MAX];
            if (n < sizeof line) {
                memcpy(line, s, n), line[n] = 0;
                if (!strcmp(line, "done")) juice_set_remote_gathering_done(a);
                else if (!g_force_relay || strstr(line, " typ relay")) juice_add_remote_candidate(a, line);
            }
            s += n + (e ? 1 : 0);
        }
    }
    plat_unlock(&g_plock);
}

// The room's members as the service says: a slot that changed hands loses its connection; the lower slot of every
// pair without one offers.
static void on_members(const char *members, uint32_t room, int my_slot) {
    char names[SYSLINK_SLOTS + 1][SYSLINK_NAME_MAX + 1];
    memset(names, 0, sizeof names);
    for (const char *m = nxj_first(members); m; m = nxj_next(m)) {
        int64_t slot = 0;
        if (nxj_int(nxj_get(m, "slot"), &slot) && slot >= 1 && slot <= SYSLINK_SLOTS)
            nxj_text(nxj_get(m, "name"), names[slot], sizeof names[slot]);
    }
    int offer[SYSLINK_SLOTS + 1] = {0};
    plat_lock(&g_plock);
    for (int s = 1; s <= SYSLINK_SLOTS; s++) {
        if (s == my_slot) continue;
        Peer *p = &g_peers[s];
        if (strcmp(p->name, names[s])) {
            if (p->agent || p->name[0]) mod_log("syslink: slot %d is %s now", s, names[s][0] ? names[s] : "free");
            peer_end_locked(s);
            snprintf(p->name, sizeof p->name, "%s", names[s]);
        }
        if (names[s][0] && !p->agent && my_slot < s) offer[s] = 1;
    }
    plat_unlock(&g_plock);
    plat_lock(&g_lock);
    if (g_view.room == room) {
        for (int s = 1; s <= SYSLINK_SLOTS; s++) snprintf(g_view.members[s - 1].name, sizeof g_view.members[s - 1].name, "%s", names[s]);
    }
    plat_unlock(&g_lock);
    for (int s = 1; s <= SYSLINK_SLOTS; s++)
        if (offer[s]) peer_offer(s);
}

// ---- the room this copy is in
static void enter_room(const char *answer) {
    const char *v = nxj_value(answer);
    int64_t room = 0, slot = 0;
    if (!nxj_int(nxj_get(v, "room"), &room) || !nxj_int(nxj_get(v, "slot"), &slot) || slot < 1 || slot > SYSLINK_SLOTS) return;
    peers_end_all();
    plat_lock(&g_lock);
    g_view.room = (uint32_t)room;
    g_view.slot = (int)slot;
    nxj_text(nxj_get(v, "host"), g_view.host, sizeof g_view.host);
    memset(g_view.members, 0, sizeof g_view.members);
    plat_unlock(&g_lock);
    atomic_store(&g_my_slot, (int)slot);
    mod_log("syslink: in match %u as slot %d (10.88.0.%d)", (unsigned)room, (int)slot, (int)slot);
    plat_event_set(g_ev_wake);
}

static void out_of_room(const char *why) {
    if (!atomic_exchange(&g_my_slot, 0)) return;
    peers_end_all();
    plat_lock(&g_lock);
    g_view.room = 0, g_view.slot = 0, g_view.host[0] = 0;
    memset(g_view.members, 0, sizeof g_view.members);
    plat_unlock(&g_lock);
    mod_log("syslink: out of the match (%s)", why);
}

// ---- the events thread
static void events_thread(void *arg) {
    (void)arg;
    char *body = malloc(EVENTS_CAP);
    uint32_t last_room = 0;
    while (body && !atomic_load(&g_stop)) {
        plat_lock_shared(&g_lock);
        const uint32_t room = g_view.room;
        plat_unlock_shared(&g_lock);
        if (!room) {
            last_room = 0;
            plat_event_wait(g_ev_wake, 1000);
            continue;
        }
        char path[64];
        snprintf(path, sizeof path, "/syslink/v1/events?wait=%d", room == last_room ? EVENTS_WAIT_S : 0);
        last_room = room;
        const int st = service_call("GET", path, NULL, body, EVENTS_CAP, (EVENTS_WAIT_S + 10) * 1000);
        if (atomic_load(&g_stop)) break;
        if (st == 409) {
            plat_lock_shared(&g_lock);
            const int same = g_view.room == room;
            plat_unlock_shared(&g_lock);
            if (same) out_of_room("the server no longer has this copy in it");
            continue;
        }
        if (st != 200) {
            plat_sleep_ms(2000);
            continue;
        }
        const char *v = nxj_value(body);
        int64_t got_room = 0, slot = 0;
        if (!nxj_int(nxj_get(v, "room"), &got_room) || (uint32_t)got_room != room || !nxj_int(nxj_get(v, "slot"), &slot)) continue;
        on_members(nxj_get(v, "members"), room, (int)slot);
        for (const char *e = nxj_first(nxj_get(v, "events")); e; e = nxj_next(e)) {
            char type[16] = "";
            nxj_str(nxj_get(e, "type"), type, sizeof type);
            if (strcmp(type, "signal")) continue;
            int64_t from = 0;
            static char data[8192];   // this thread's only
            if (nxj_int(nxj_get(e, "from"), &from) && nxj_str(nxj_get(e, "data"), data, sizeof data)) on_signal((int)from, data);
        }
    }
    free(body);
}

// ---- the control thread
typedef struct {
    char server[256], base[256], accounts[300], name[SEATAPI_NAME_MAX + 1], pin[SEATAPI_SECRET_MAX + 1];
} Account;

// The account the settings hold, and the server's base URL. 0: not signed in.
static int read_account(Account *a) {
    memset(a, 0, sizeof *a);
    OnlineSnapshot s;
    online_core_snapshot(&s);
    if (!s.has_pin || !s.name[0] || !s.server[0] || !seatapi_base(s.server, a->base, sizeof a->base)) return 0;
    snprintf(a->server, sizeof a->server, "%s", s.server);
    snprintf(a->accounts, sizeof a->accounts, "%s", s.accounts[0] ? s.accounts : a->base);
    snprintf(a->name, sizeof a->name, "%s", s.name);
    online_core_setting_get("pin", a->pin, sizeof a->pin);
    return a->pin[0] != 0;
}

// The matches service: an https:// server without a port has it on the same address (its proxy sends /syslink/ there),
// never in the clear; a server with a port, on the next one (7000 -> 7001).
int syslink_service_of(const char *base, char *out, size_t cap) {
    const char *host = strstr(base, "://");
    host = host ? host + 3 : base;
    const char *colon = strrchr(host, ':');
    if (!colon) {
        if (strncmp(base, "https://", 8) || strlen(base) >= cap) return 0;
        snprintf(out, cap, "%s", base);
        return 1;
    }
    if (strchr(colon, '/')) return 0;
    const long port = strtol(colon + 1, NULL, 10);
    if (port <= 0 || port >= 65535) return 0;
    snprintf(out, cap, "%.*s:%ld", (int)(colon - base), base, port + 1);
    return 1;
}

// SPYMP_SYSLINK names another one (to test).
static int service_of(const char *base, char *out, size_t cap) {
    if (plat_getenv("SPYMP_SYSLINK", out, cap) && out[0]) {
        size_t n = strlen(out);
        while (n && out[n - 1] == '/') out[--n] = 0;
        return 1;
    }
    return syslink_service_of(base, out, cap);
}

static void read_turn(const char *v) {
    const char *t = nxj_get(v, "turn");
    if (!nxj_is_object(t)) return;
    int64_t port = 0;
    plat_lock(&g_lock);
    nxj_text(nxj_get(t, "host"), g_turn_host, sizeof g_turn_host);
    nxj_text(nxj_get(t, "username"), g_turn_user, sizeof g_turn_user);
    nxj_text(nxj_get(t, "password"), g_turn_pass, sizeof g_turn_pass);
    g_turn_port = nxj_int(nxj_get(t, "port"), &port) ? (int)port : 0;
    plat_unlock(&g_lock);
}

static void list_rooms(void) {
    char *body = malloc(ANSWER_CAP);
    if (!body) return;
    const int st = service_call("GET", "/syslink/v1/rooms", NULL, body, ANSWER_CAP, 10000);
    if (st == 200) {
        const char *v = nxj_value(body);
        read_turn(v);
        SyslinkRoom rooms[SYSLINK_ROOMS_MAX];
        int n = 0;
        for (const char *r = nxj_first(nxj_get(v, "rooms")); r && n < SYSLINK_ROOMS_MAX; r = nxj_next(r)) {
            int64_t id = 0, players = 0;
            if (!nxj_int(nxj_get(r, "id"), &id)) continue;
            for (const char *p = nxj_first(nxj_get(r, "players")); p; p = nxj_next(p)) players++;
            rooms[n].id = (uint32_t)id;
            rooms[n].players = (int)players;
            nxj_text(nxj_get(r, "host"), rooms[n].host, sizeof rooms[n].host);
            n++;
        }
        plat_lock(&g_lock);
        memcpy(g_view.rooms, rooms, sizeof rooms[0] * (size_t)n);
        g_view.nrooms = n;
        g_view.listed = 1;
        plat_unlock(&g_lock);
        // the server may have this copy in a room it did not join this run (a restart of the game): out of it
        const char *you = nxj_get(v, "you");
        int64_t in = 0;
        if (nxj_is_object(you) && nxj_int(nxj_get(you, "room"), &in) && !atomic_load(&g_my_slot))
            service_call("POST", "/syslink/v1/leave", NULL, body, ANSWER_CAP, 10000);
        plat_lock(&g_lock);
        if (g_view.state == SYSLINK_NO_SERVICE) g_view.state = SYSLINK_READY, g_view.note[0] = 0;   // it answers again
        plat_unlock(&g_lock);
    } else if (st == 404 || st == 0) {
        char service[256];
        plat_lock_shared(&g_lock);
        snprintf(service, sizeof service, "%s", g_service);
        plat_unlock_shared(&g_lock);
        set_note(SYSLINK_NO_SERVICE, "No matches service at %s", service);
    }
    free(body);
}

static void run_command(int cmd, uint32_t room) {
    char *body = malloc(ANSWER_CAP), path[64];
    if (!body) return;
    plat_lock(&g_lock);
    g_view.busy = 1;
    plat_unlock(&g_lock);
    int st = 0;
    if (cmd == CMD_LEAVE) {
        st = service_call("POST", "/syslink/v1/leave", NULL, body, ANSWER_CAP, 10000);
        out_of_room("left");
    } else {
        if (cmd == CMD_HOST) snprintf(path, sizeof path, "/syslink/v1/rooms");
        else snprintf(path, sizeof path, "/syslink/v1/rooms/%u/join", (unsigned)room);
        st = service_call("POST", path, NULL, body, ANSWER_CAP, 10000);
        if (st == 200) {
            out_of_room("another match");
            enter_room(body);
        } else {
            char code[48] = "";
            nxj_str(nxj_get(nxj_get(nxj_value(body), "error"), "code"), code, sizeof code);
            mod_log("syslink: %s refused (%d %s)", cmd == CMD_HOST ? "hosting" : "joining", st, code);
            plat_lock(&g_lock);
            snprintf(g_view.error, sizeof g_view.error, "%s",
                     !strcmp(code, "ROOM_FULL")        ? mod_tr("spyagentmp.sl.e_full", "That match is full.")
                     : !strcmp(code, "ROOM_NOT_FOUND") ? mod_tr("spyagentmp.sl.e_gone", "That match is over.")
                     : !strcmp(code, "ROOMS_FULL")     ? mod_tr("spyagentmp.sl.e_rooms", "The server has no room for another match.")
                     : st == 0                         ? mod_tr("spyagentmp.sl.e_offline", "The server does not answer.")
                                                       : mod_tr("spyagentmp.sl.e_refused", "The server refused. Try again."));
            plat_unlock(&g_lock);
        }
    }
    plat_lock(&g_lock);
    g_view.busy = atomic_load(&g_cmd) != CMD_NONE;   // another one came meanwhile
    plat_unlock(&g_lock);
    g_list_at = 0;   // the list again at once
    free(body);
}

// Candidates libjuice found, one signal per peer.
static void flush_queue(void) {
    QueuedLine q[QUEUE_MAX];
    plat_lock(&g_qlock);
    const int n = g_queued;
    memcpy(q, g_queue, sizeof q[0] * (size_t)n);
    g_queued = 0;
    plat_unlock(&g_qlock);
    for (int s = 1; s <= SYSLINK_SLOTS; s++) {
        char msg[4000] = "c";
        size_t len = 1;
        for (int i = 0; i < n; i++) {
            if (q[i].slot != s || q[i].gen != g_peers[s].gen) continue;
            const size_t l = strlen(q[i].line);
            if (len + l + 2 >= sizeof msg) break;
            msg[len++] = '\n';
            memcpy(msg + len, q[i].line, l + 1);
            len += l;
        }
        if (len > 1) send_signal(s, msg);
    }
}

// Connections that came up (logged once, with the path) or failed (the offerer tries again).
static void watch_peers(void) {
    int reoffer[SYSLINK_SLOTS + 1] = {0};
    const uint64_t now = plat_ms();
    plat_lock(&g_plock);
    for (int s = 1; s <= SYSLINK_SLOTS; s++) {
        Peer *p = &g_peers[s];
        if (!p->agent) continue;
        const int st = atomic_load(&p->state);
        if ((st == JUICE_STATE_CONNECTED || st == JUICE_STATE_COMPLETED) && p->link == SYSLINK_LINK_CONNECTING) {
            char local[JUICE_MAX_CANDIDATE_SDP_STRING_LEN] = "", remote[JUICE_MAX_CANDIDATE_SDP_STRING_LEN] = "";
            juice_get_selected_candidates(p->agent, local, sizeof local, remote, sizeof remote);
            const int relay = strstr(local, " typ relay") || strstr(remote, " typ relay");
            p->link = relay ? SYSLINK_LINK_RELAY : SYSLINK_LINK_DIRECT;
            mod_log("syslink: linked with %s (slot %d) %s in %u ms: %s <-> %s", p->name, s,
                    relay ? "through the relay" : "directly", (unsigned)(now - p->started), local, remote);
        } else if (st == JUICE_STATE_FAILED && p->link != SYSLINK_LINK_FAILED) {
            p->link = SYSLINK_LINK_FAILED;
            mod_log("syslink: the connection with %s (slot %d) failed", p->name, s);
            if (p->offerer) p->started = now - CONNECT_MS + 3000;   // again in 3 s
        }
        if (p->offerer && p->link != SYSLINK_LINK_DIRECT && p->link != SYSLINK_LINK_RELAY && now - p->started > CONNECT_MS)
            reoffer[s] = 1;
    }
    plat_unlock(&g_plock);
    for (int s = 1; s <= SYSLINK_SLOTS; s++)
        if (reoffer[s]) peer_offer(s);
}

static void ctl_thread(void *arg) {
    (void)arg;
    Account acct, now_acct;
    memset(&acct, 0, sizeof acct);
    char session_id[80] = "", session_key[160] = "";
    uint64_t seat_at = 0;
    uint32_t backoff = 5000;
    while (!atomic_load(&g_stop)) {
        // the account: a change (signed out, another gamertag or server) ends the seat and the match
        const int signed_in = read_account(&now_acct);
        if (!signed_in || strcmp(now_acct.base, acct.base) || strcmp(now_acct.name, acct.name) || strcmp(now_acct.pin, acct.pin)) {
            if (atomic_load(&g_my_slot)) {
                char tmp[256];
                service_call("POST", "/syslink/v1/leave", NULL, tmp, sizeof tmp, 5000);
                out_of_room("the account changed");
            }
            if (session_id[0]) seatapi_leave(acct.base, session_id, session_key);
            session_id[0] = session_key[0] = 0;
            plat_lock(&g_lock);
            g_ticket[0] = 0;
            g_view.nrooms = 0, g_view.listed = 0;
            plat_unlock(&g_lock);
            acct = now_acct;
            seat_at = 0, backoff = 5000;
            if (!signed_in) set_note(SYSLINK_SIGNED_OUT, "Sign in first: Help & Options, Online Settings, Online.");
            else {
                char service[256] = "";
                if (!service_of(acct.base, service, sizeof service)) {
                    set_note(SYSLINK_NO_SERVICE, "No matches service known for %s", acct.base);
                    acct.base[0] = 0;   // looked at again when the account changes
                } else {
                    plat_lock(&g_lock);
                    snprintf(g_service, sizeof g_service, "%s", service);
                    plat_unlock(&g_lock);
                    set_note(SYSLINK_SEATING, "Connecting to %s...", acct.server);
                    mod_log("syslink: %s on %s, matches at %s", acct.name, acct.base, service);
                }
            }
        }
        if (atomic_exchange(&g_ticket_bad, 0) && session_id[0]) {   // the ticket lapsed: a new seat
            seatapi_leave(acct.base, session_id, session_key);
            session_id[0] = 0, seat_at = 0;
        }
        // the seat: joined, then polled; the ticket comes with it
        if (signed_in && acct.base[0] && plat_ms() >= seat_at) {
            SeatApiView v;
            memset(&v, 0, sizeof v);
            const int joining = !session_id[0];
            SeatApiResult r = joining ? seatapi_join_account(acct.base, acct.accounts, acct.name, acct.pin, &v)
                                      : seatapi_poll(acct.base, session_id, session_key, &v);
            if (r.status / 100 == 2) {
                backoff = 5000;
                if (v.session_id[0]) snprintf(session_id, sizeof session_id, "%s", v.session_id);
                if (v.session_key[0]) snprintf(session_key, sizeof session_key, "%s", v.session_key);
                if (!strcmp(v.state, "seated") && v.ticket[0]) {
                    plat_lock(&g_lock);
                    const int first = !g_ticket[0];
                    snprintf(g_ticket, sizeof g_ticket, "%s", v.ticket);
                    if (first) g_view.state = SYSLINK_READY, g_view.note[0] = 0;
                    plat_unlock(&g_lock);
                    if (first) {
                        mod_log("syslink: seated on %s", acct.base);
                        g_list_at = 0;
                    }
                } else set_note(SYSLINK_SEATING, "In the server's queue (%d of %d)...", v.position, v.seats_total);
                seat_at = plat_ms() + (uint64_t)(v.next_poll_ms > 0 ? v.next_poll_ms : 10000);
            } else {
                if (r.status == 404 || r.status == 410) session_id[0] = 0;
                set_note(SYSLINK_REFUSED, "The server said no: %s", r.message[0] ? r.message : r.code[0] ? r.code : "no answer");
                mod_log("syslink: seat %s failed (%d %s), again in %u s", joining ? "join" : "poll", r.status, r.code,
                        (unsigned)(backoff / 1000));
                plat_lock(&g_lock);
                g_ticket[0] = 0;
                plat_unlock(&g_lock);
                seat_at = plat_ms() + (r.retry_after > 0 ? (uint64_t)r.retry_after * 1000 : backoff);
                backoff = backoff * 2 > 120000 ? 120000 : backoff * 2;
            }
        }
        plat_lock_shared(&g_lock);
        const int ready = g_ticket[0] != 0;
        plat_unlock_shared(&g_lock);
        if (ready) {
            const int cmd = atomic_exchange(&g_cmd, CMD_NONE);
            if (cmd) run_command(cmd, atomic_load(&g_cmd_room));
            if ((plat_ms() < atomic_load(&g_watch_until) || !g_turn_host[0]) && plat_ms() >= g_list_at) {
                g_list_at = plat_ms() + LIST_EVERY_MS;
                list_rooms();
            }
            flush_queue();
            watch_peers();
        } else {
            plat_lock(&g_lock);
            atomic_store(&g_cmd, CMD_NONE);
            g_view.busy = 0;
            plat_unlock(&g_lock);
        }
        plat_event_wait(g_wake, 500);
    }
    // the game's exit: out of the match, then the seat, quickly
    seatapi_set_timeout_ms(2000);
    if (atomic_load(&g_my_slot)) {
        char tmp[256];
        service_call("POST", "/syslink/v1/leave", NULL, tmp, sizeof tmp, 2000);
    }
    if (session_id[0]) seatapi_leave(acct.base, session_id, session_key);
}

// ---- the transport (the game's threads)
static int t_active(void *user) {
    (void)user;
    return atomic_load(&g_my_slot) != 0;
}

static uint32_t t_title_address(void *user) {
    (void)user;
    const int slot = atomic_load(&g_my_slot);
    return slot ? VNET | (uint32_t)slot : 0;
}

static void send_to(int slot, const uint8_t *packet, size_t len) {
    juice_agent_t *a = g_peers[slot].agent;
    const int st = atomic_load(&g_peers[slot].state);
    if (a && (st == JUICE_STATE_CONNECTED || st == JUICE_STATE_COMPLETED)) juice_send(a, (const char *)packet, len);
}

static void t_send(void *user, uint32_t to, uint16_t to_port, uint16_t port, const uint8_t *data, uint32_t len) {
    (void)user;
    const int me = atomic_load(&g_my_slot);
    if (!me || len > PACKET_MAX) return;
    uint8_t packet[PACKET_MAX + HEADER];
    packet[0] = (uint8_t)(to_port >> 8), packet[1] = (uint8_t)to_port;
    packet[2] = (uint8_t)(port >> 8), packet[3] = (uint8_t)port;
    memcpy(packet + HEADER, data, len);
    plat_lock_shared(&g_plock);
    if (to == BROADCAST || to == (VNET | 0xFFu)) {
        for (int s = 1; s <= SYSLINK_SLOTS; s++)
            if (s != me) send_to(s, packet, len + HEADER);
    } else if ((to & 0xFFFFFF00u) == VNET) {
        const int s = (int)(to & 0xFFu);
        if (s >= 1 && s <= SYSLINK_SLOTS && s != me) send_to(s, packet, len + HEADER);
    }
    plat_unlock_shared(&g_plock);
}

static void t_session_key(void *user, int registered) {
    (void)user;
    mod_log("syslink: the game %s a System Link match", registered ? "made or joined" : "left");
}

static const GeSyslinkTransport kTransport = {
    .size = sizeof(GeSyslinkTransport), .user = NULL, .active = t_active, .title_address = t_title_address,
    .opened = NULL, .closed = NULL, .send = t_send, .session_key = t_session_key,
};

// ---- the page's side
void syslink_view(SyslinkView *out) {
    plat_lock_shared(&g_lock);
    *out = g_view;
    plat_unlock_shared(&g_lock);
    plat_lock_shared(&g_plock);
    for (int s = 1; s <= SYSLINK_SLOTS; s++) out->members[s - 1].link = s == out->slot ? SYSLINK_LINK_NONE : g_peers[s].link;
    plat_unlock_shared(&g_plock);
}

void syslink_watch(void) {
    const uint64_t until = plat_ms() + WATCH_MS, was = atomic_exchange(&g_watch_until, until);
    if (plat_ms() >= was && g_wake) plat_event_set(g_wake);   // it was not watched: listed now
}

static void command(int cmd, uint32_t room) {
    plat_lock(&g_lock);
    g_view.busy = 1;
    g_view.error[0] = 0;
    atomic_store(&g_cmd_room, room);
    atomic_store(&g_cmd, cmd);
    plat_unlock(&g_lock);
    if (g_wake) plat_event_set(g_wake);
}
void syslink_host(void) { command(CMD_HOST, 0); }
void syslink_join(uint32_t room) { command(CMD_JOIN, room); }
void syslink_leave(void) { command(CMD_LEAVE, 0); }

// ---- Multiplayer > Infinity (GePluginOnline): the game's menu thread
static int o_state(void *user, char *text, uint32_t size) {
    (void)user;
    SyslinkView v;
    syslink_view(&v);
    syslink_watch();
    snprintf(text, size, "%s", v.state != SYSLINK_READY ? v.note : v.error);
    if (v.state != SYSLINK_READY && !v.room) return GE_ONLINE_OFF;
    if (v.busy) return GE_ONLINE_BUSY;
    if (!v.room) return GE_ONLINE_READY;
    if (!strcmp(v.host, v.members[v.slot - 1].name) || v.slot == 1) return GE_ONLINE_IN;
    // joined: once the host (slot 1, who made the room) can be reached
    const int link = v.members[0].link;
    return link == SYSLINK_LINK_DIRECT || link == SYSLINK_LINK_RELAY ? GE_ONLINE_IN : GE_ONLINE_BUSY;
}

static int o_matches(void *user, GeOnlineMatch *out, int max) {
    (void)user;
    SyslinkView v;
    syslink_view(&v);
    if (!v.listed) return -1;
    int n = 0;
    for (; n < v.nrooms && n < max; n++) {
        out[n].id = v.rooms[n].id;
        snprintf(out[n].host, sizeof out[n].host, "%s", v.rooms[n].host);
        out[n].players = v.rooms[n].players;
        out[n].max_players = SYSLINK_SLOTS;
    }
    return n;
}

static void o_host(void *user) { (void)user, syslink_host(); }
static void o_join(void *user, uint32_t id) { (void)user, syslink_join(id); }
static void o_leave(void *user) { (void)user, syslink_leave(); }

static const GePluginOnline kOnline = {
    .size = sizeof(GePluginOnline), .user = NULL, .entry = "Infinity",
    .state = o_state, .matches = o_matches, .host = o_host, .join = o_join, .leave = o_leave,
};
const GePluginOnline *syslink_online(void) { return &kOnline; }

void syslink_start(const GePluginApi *api, GePlugin *self) {
    g_api = api, g_self = self;
    char v[16] = "";
    g_force_relay = plat_getenv("SPYMP_SYSLINK_RELAY", v, sizeof v) && v[0] == '1';
    juice_set_log_handler(juice_log);
    juice_set_log_level(plat_getenv("SPYMP_SYSLINK_DEBUG", v, sizeof v) && v[0] == '1' ? JUICE_LOG_LEVEL_DEBUG : JUICE_LOG_LEVEL_WARN);
    g_wake = plat_event_new(0);
    g_ev_wake = plat_event_new(0);
    if (!g_wake || !g_ev_wake) {
        mod_log("syslink: no events: System Link stays on the LAN");
        return;
    }
    if (!api->syslink_set(self, &kTransport)) {
        mod_log("syslink: another mod carries System Link: online matches are off");
        return;
    }
    g_ctl = plat_thread_new(ctl_thread, NULL);
    g_events = plat_thread_new(events_thread, NULL);
    mod_log("syslink: ready%s", g_force_relay ? " (relayed paths only: SPYMP_SYSLINK_RELAY)" : "");
}

void syslink_stop(void) {
    atomic_store(&g_stop, 1);
    if (g_wake) plat_event_set(g_wake);
    if (g_ev_wake) plat_event_set(g_ev_wake);
    if (g_ctl) plat_thread_join(g_ctl), g_ctl = NULL;   // leaves the room: the events call ends with it
    if (g_events) plat_thread_join(g_events), g_events = NULL;
    atomic_store(&g_my_slot, 0);
    peers_end_all();
    if (g_api) g_api->syslink_set(g_self, NULL);
}
