/**
 * overlay_theme.h - the overlay's look: an MI6 dossier, as GE's own file
 * select and briefings are. Manila paper, typewritten ink, a red rubber
 * stamp, gold from the GoldenEye logo, GE's red crosshair for the pointer.
 */
#ifndef OVERLAY_THEME_H
#define OVERLAY_THEME_H

#include "imgui.h"

namespace ov {

/* palette */
const ImU32 PAPER     = IM_COL32(205, 190, 140, 255);   /* manila folder */
const ImU32 PAPER_LT  = IM_COL32(222, 211, 170, 255);   /* the sheet inside */
const ImU32 PAPER_DK  = IM_COL32(172, 156, 108, 255);   /* a tab behind */
const ImU32 PAPER_EDGE= IM_COL32(128, 112,  72, 255);
const ImU32 INK       = IM_COL32( 38,  32,  22, 255);   /* typewriter ribbon */
const ImU32 INK_DIM   = IM_COL32( 96,  84,  60, 255);
const ImU32 STAMP     = IM_COL32(176,  30,  30, 255);   /* CLASSIFIED */
const ImU32 CROSSHAIR = IM_COL32(230,  28,  28, 255);   /* GE's aim */
const ImU32 GOLD      = IM_COL32(196, 154,  36, 255);   /* the GoldenEye logo */
const ImU32 GO        = IM_COL32( 40, 110,  44, 255);   /* ready / connected */
const ImU32 SHADE     = IM_COL32(  8,  10,   6, 170);   /* the game behind, dimmed */

extern ImFont *fontUi;      /* labels, buttons */
extern ImFont *fontType;    /* typewritten data: names, addresses, chat */

/* px at 1080p -> px now */
float S(float px);

/* text rotated about its centre (rubber stamps) */
void stampText(ImDrawList *dl, ImFont *font, float size, ImVec2 centre, ImU32 col, float radians, const char *text);
/* GE's crosshair */
void crosshair(ImDrawList *dl, ImVec2 p, float r, ImU32 col);
/* a paper clip, top-left of a sheet */
void paperClip(ImDrawList *dl, ImVec2 p, float h);

} /* namespace ov */

float ovThemeScaleFor(float w, float h);
void ovThemeApply(float scale);
void ovThemeLoadFonts(void);

#endif
