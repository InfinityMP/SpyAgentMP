// SpyAgentMP's tests, without the game: the mod's sources against fakes of what GoldenEye 007 XBLA PC and the servers give.
// Grow a fake API table here as plugin.c grows.
#include "mod.h"
#include "page.h"
#include "seatapi.h"
#include "syslink.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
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

// The text without its spaces: rows break at spaces and drop them.
static void unspaced(const char *s, char *out, size_t cap) {
    size_t n = 0;
    for (; *s && n + 1 < cap; s++)
        if (*s != ' ') out[n++] = *s;
    out[n] = 0;
}

// About shows NobodyPlaysLonelyNow's attribution line whole and unchanged (its rows open the link), the license and
// the source, and fits the game's page.
static void about_page(void) {
    CHECK(!strcmp(spymp_attribution, "Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow"));
    GePluginRow rows[16];
    spymp_page_about(1);
    const int n = spymp_page()->rows(NULL, rows, 16);
    CHECK(n > 0 && n <= 13);
    char shown[512] = "", want[512], got[512];
    int link = 0, license = 0, source = 0;
    for (int i = 0; i < n; i++) {
        if (rows[i].kind == GE_ROW_ACTION && (!link || rows[i].action == link)) {
            if (!link && strncmp(rows[i].label, "Built on", 8)) continue;
            link = rows[i].action;
            strncat(shown, rows[i].label, sizeof shown - strlen(shown) - 1);
        }
        if (!strcmp(rows[i].label, "License: GNU AGPL-3.0-or-later +")) license = 1;
        if (!strncmp(rows[i].label, "Source:", 7) && rows[i].kind == GE_ROW_ACTION) source = 1;
        if (getenv("SPYMP_TEST_SHOW")) fprintf(stderr, "row %2d kind %d %-38s|%s\n", i, rows[i].kind, rows[i].label, rows[i].value ? rows[i].value : "");
    }
    unspaced(spymp_attribution, want, sizeof want);
    unspaced(shown, got, sizeof got);
    CHECK(link && !strcmp(got, want));
    CHECK(license && source);
    spymp_page_about(0);
}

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
    // The official server moved to infinitymp.dev: its old addresses are read as the new one, others as they are.
    char base[300];
    CHECK(seatapi_base("http://216.238.102.237:7002", base, sizeof base) && !strcmp(base, "https://spyagentmp.infinitymp.dev"));
    CHECK(seatapi_base("HTTPS://SpyAgentMP.anarqz.dev/", base, sizeof base) && !strcmp(base, "https://spyagentmp.infinitymp.dev"));
    CHECK(seatapi_base("https://spyagentmp.infinitymp.dev", base, sizeof base) && !strcmp(base, "https://spyagentmp.infinitymp.dev"));
    CHECK(seatapi_base("https://play.example.net:7000", base, sizeof base) && !strcmp(base, "https://play.example.net:7000"));
    CHECK(seatapi_retired("https://spyagentmp.anarqz.dev") && !seatapi_retired("https://spyagentmp.infinitymp.dev"));
    about_page();
    if (failures) return 1;
    puts("spyagentmp tests: ok");
    return 0;
}
