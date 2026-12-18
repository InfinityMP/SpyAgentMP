// SpyAgentMP's tests, without the game: the mod's sources against fakes of what GoldenEye 007 XBLA PC and the servers give.
// Grow a fake API table here as plugin.c grows.
#include "mod.h"
#include "syslink.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

const char *npln_tr(const char *key, const char *en);

// plugin.c's, which needs the game: its log to stderr
void mod_log(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}

static int failures;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

int main(void) {
    CHECK(mod_same_conversions("%d players", "%d joueurs"));
    CHECK(!mod_same_conversions("%s players", "%d players"));
    CHECK(strcmp(npln_tr("account.title", "Account"), "Account") == 0);
    char url[64];
    CHECK(syslink_service_of("https://spyagentmp.anarqz.dev", url, sizeof url) && !strcmp(url, "https://spyagentmp.anarqz.dev"));
    CHECK(syslink_service_of("https://spyagentmp.infinitymp.dev", url, sizeof url) && !strcmp(url, "https://spyagentmp.infinitymp.dev"));
    CHECK(syslink_service_of("http://216.238.102.237:7002", url, sizeof url) && !strcmp(url, "http://216.238.102.237:7003"));
    CHECK(syslink_service_of("https://play.example.net:7000", url, sizeof url) && !strcmp(url, "https://play.example.net:7001"));
    CHECK(!syslink_service_of("http://play.example.net", url, sizeof url));
    CHECK(!syslink_service_of("http://play.example.net:65535", url, sizeof url));
    if (failures) return 1;
    puts("spyagentmp tests: ok");
    return 0;
}
