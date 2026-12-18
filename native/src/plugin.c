// SpyAgentMP: the entry point GoldenEye 007 XBLA PC calls (ge_plugin.h), and the wiring of everything else.
//
// At the game's start, in order (npln skill references/mod.md, "What the mod provides to the mod core"):
//   1. check the API's size, and keep the game's table;
//   2. the server list's files and announcer (the official Beholder, or SPYMP_DIRECTORY), the provider, then
//      online_core_start(&host) and servers_follow() on its worker;
//   3. the Infinity Account page (inf_start) as the game's Online page (page.c).
//   4. System Link over the internet (syslink.c): the transport, idle until the player is in an online match, and
//      Multiplayer > Infinity, where matches are made and joined.
#include "mod.h"
#include "page.h"
#include "syslink.h"

#include "plat.h"
#include "infinity/inf.h"
#include "online/account.h"
#include "online/core.h"
#include "online/providers.h"
#include "online/servers.h"
#include "online/store.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define SPYMP_DEFAULT_DIRECTORY "https://beholder.infinitymp.dev"   // (beholder.anarqz.dev is the same Beholder)

static const GePluginApi *g_api;
static GePlugin *g_self;

// ---- mod_log: the game's log (tagged [mod spyagentmp]); stderr before the game's table is known
void mod_log(const char *fmt, ...) {
    char line[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    if (g_api) g_api->log(g_self, GE_LOG_INFO, line);
    else fprintf(stderr, "[spyagentmp] %s\n", line);
}

// ---- the OnlineHost (online/core.h): the game's per-player mod settings, its log
static void host_log(void *ctx, const char *line) {
    (void)ctx;
    g_api->log(g_self, GE_LOG_INFO, line);
}
static int host_setting_get(void *ctx, const char *key, char *out, size_t cap) {
    (void)ctx;
    if (!out || cap == 0) return 0;
    out[0] = 0;
    return g_api->setting_get(g_self, key, out, (uint32_t)cap);
}
static int host_setting_set(void *ctx, const char *key, const char *value) {
    (void)ctx;
    g_api->setting_set(g_self, key, value ? value : "");
    return 1;
}
static void host_invalidate(void *ctx) { (void)ctx; }   // the game asks for the page's rows every frame

// The providers of online play: Infinity's servers.
static const OnlineProvider kProviders[] = {{.id = "spyagentmp", .name = "Infinity"}};

// A server can name an Identity Provider the settings do not have yet: asked once at each start, on the worker.
static void job_follow(void *arg) {
    (void)arg;
    servers_follow();
    account_consent_sync(0);
}

static void open_url(const char *url) { plat_open_url(url); }

// Signed in on Infinity (a gamertag with its PIN or device key, as the Account page counts it): the game plays
// under the gamertag, and its menus no longer let the name be changed. Signed out: the player's own name again.
// Runs after every change of the core's state, on the thread that changed it; the game takes it at its next poll.
static void follow_name(void) {
    if (!GE_PLUGIN_HAS(g_api, lock_player_name) || !g_api->lock_player_name) return;
    OnlineSnapshot s;
    online_core_snapshot(&s);
    g_api->lock_player_name(g_self, s.has_pin && s.name[0] ? s.name : NULL);
}

static void on_exit_game(void *user) {
    (void)user;
    syslink_stop();
    online_core_stop();
}

GE_PLUGIN_EXPORT int ge_plugin_init(const GePluginApi *api, uint32_t api_version, GePlugin *self, const char **message) {
    (void)api_version;
    if (!api || api->version < 1 || !GE_PLUGIN_HAS(api, on_exit)) {
        *message = "this game is older than SpyAgentMP's plugin API";
        return 1;
    }
    g_api = api;
    g_self = self;

    // Files: the server list's in this player's mod data folder. A copy started with --instance N keeps its own
    // Infinity accounts there too; otherwise they are the user's, shared with the other Infinity games.
    const char *data = api->data_dir(self);
    servers_set_dir(data);
    if (api->instance > 0) store_set_dir(data);
    char directory[256] = "";
    if (!plat_getenv("SPYMP_DIRECTORY", directory, sizeof directory) || !directory[0])
        snprintf(directory, sizeof directory, "%s", SPYMP_DEFAULT_DIRECTORY);
    servers_set_default_beholder(directory);
    providers_set(kProviders, (int)(sizeof kProviders / sizeof kProviders[0]));

    OnlineHost host = {.ctx = NULL, .where = ONLINE_HOST_GAME, .log = host_log, .setting_get = host_setting_get,
                       .setting_set = host_setting_set, .invalidate = host_invalidate};
    online_core_on_change(follow_name);
    if (!online_core_start(&host)) {
        *message = "the online core has no worker thread";
        return 2;
    }
    servers_on_selected = account_server_selected;
    account_sync();
    account_migrate_retired();   // settings on an old official address (the IP, anarqz.dev) move to infinitymp.dev
    online_core_post(job_follow, NULL);
    inf_start();
    inf_set_links(NULL, NULL, open_url);
    api->on_exit(self, on_exit_game, NULL);

    if (!api->page_set(self, spymp_page())) {
        online_core_stop();
        *message = "the game refused the Online page";
        return 3;
    }
    syslink_start(api, self);
    if (GE_PLUGIN_HAS(api, online_set) && api->online_set) {
        if (api->online_set(self, syslink_online())) spymp_page_matches(0);   // Multiplayer > Infinity has them
        else mod_log("another mod has the online matches of the Multiplayer menu");
    }
    mod_log("SpyAgentMP %s on GoldenEye %s (build %.16s), instance %d, directory %s", SPYMP_VERSION,
            api->port_version, api->game_build, api->instance, directory);
    return 0;
}
