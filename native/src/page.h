// The Online page in GoldenEye's menu (Help & Options > Online Settings > Online): NPLN's Infinity Account page
// (npln/mod-core/src/infinity/inf_page.h) drawn as the game's own rows (ge_plugin.h GePluginPage).
#ifndef SPYMP_PAGE_H
#define SPYMP_PAGE_H

#include "ge_plugin.h"

// The page the mod hands to page_set: its rows(), act() and field_set() run InfUi over the game's rows.
const GePluginPage *spymp_page(void);
// Whether the page has the matches too: on a game without Multiplayer > Infinity (online_set).
void spymp_page_matches(int on);
// The page shows About (opened from its last row): the attribution line, the license and the source.
void spymp_page_about(int on);
// NobodyPlaysLonelyNow's attribution line (npln/ADDITIONAL-TERMS.md section 1), as About shows it.
extern const char *const spymp_attribution;

#endif
