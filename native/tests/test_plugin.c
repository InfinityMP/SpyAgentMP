// GoldenEyeXBLAMP's tests, without the game: the mod's sources against fakes of what GoldenEye 007 XBLA PC and the servers give.
// Grow a fake API table here as plugin.c grows.
#include "mod.h"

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
    if (failures) return 1;
    puts("gexblamp tests: ok");
    return 0;
}
