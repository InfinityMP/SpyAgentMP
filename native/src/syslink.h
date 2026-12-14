// System Link over the internet: the transport GoldenEye's System Link plays through while the player is in an online
// match (syslink.c), and what the page shows of it.
#ifndef GEXMP_SYSLINK_H
#define GEXMP_SYSLINK_H

#include "ge_plugin.h"

#include <stdint.h>

enum { SYSLINK_ROOMS_MAX = 8, SYSLINK_SLOTS = 4, SYSLINK_NAME_MAX = 16 };

enum {
    SYSLINK_SIGNED_OUT = 0,   // no Infinity account on a server: nothing runs
    SYSLINK_SEATING,          // asking the server for a seat (its ticket opens the matches)
    SYSLINK_READY,            // the matches can be listed, hosted, joined
    SYSLINK_REFUSED,          // the server said no (note says why); asked again later
    SYSLINK_NO_SERVICE,       // the server has no matches service (note says where it was looked for)
};

// How this copy reaches another member of the match.
enum { SYSLINK_LINK_NONE = 0, SYSLINK_LINK_CONNECTING, SYSLINK_LINK_DIRECT, SYSLINK_LINK_RELAY, SYSLINK_LINK_FAILED };

typedef struct {
    uint32_t id;
    char host[SYSLINK_NAME_MAX + 1];
    int players;
} SyslinkRoom;

typedef struct {
    char name[SYSLINK_NAME_MAX + 1];   // "" for a free slot
    int link;                          // SYSLINK_LINK_*; NONE for this copy's own slot
} SyslinkMember;

typedef struct {
    int state;                // SYSLINK_*
    char note[120];
    int busy;                 // a host, join or leave is under way
    int listed;               // the list below was read at least once
    int nrooms;
    SyslinkRoom rooms[SYSLINK_ROOMS_MAX];
    uint32_t room;            // the match this copy is in; 0 none
    int slot;                 // 1-4 in it
    char host[SYSLINK_NAME_MAX + 1];
    SyslinkMember members[SYSLINK_SLOTS];   // by slot - 1
} SyslinkView;

// At the game's start, after the online core: sets the transport (inactive until a match is joined) and starts the
// threads. Its end comes with syslink_stop, at the game's exit.
void syslink_start(const GePluginApi *api, GePlugin *self);
void syslink_stop(void);

void syslink_view(SyslinkView *out);
// The page shows the matches: the list is read again while it does (every 3 s at most).
void syslink_watch(void);
void syslink_host(void);
void syslink_join(uint32_t room);
void syslink_leave(void);

#endif
