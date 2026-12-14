// The Online page in GoldenEye's menu (Help & Options > Online Settings > Online): NPLN's Infinity Account page
// (npln/mod-core/src/infinity/inf_page.h) drawn as the game's own rows (ge_plugin.h GePluginPage).
#ifndef GEXMP_PAGE_H
#define GEXMP_PAGE_H

#include "ge_plugin.h"

// The page the mod hands to page_set: its rows(), act() and field_set() run InfUi over the game's rows.
const GePluginPage *gexmp_page(void);

#endif
