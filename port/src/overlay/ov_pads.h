/**
 * ov_pads.h - button glyphs for the controller in the player's hands: Xbox
 * letters, PlayStation shapes, Nintendo's mirrored letters, Joy-Cons held
 * sideways, and key caps for the keyboard. They follow the last device used.
 *
 * The glyph drawing is mkw-recomp's UI kit (runtime/ui/kit/pads/kit_pads.cpp,
 * commit 733fb204, MIT License, Copyright (c) 2026 Adrià), trimmed to the
 * glyphs and drawn with this overlay's fonts. Its families' labels and the
 * face-layout rule follow MKWMP's launcher (github.com/anarqz/mkwmp, commit
 * 77bbef6, MIT).
 */
#ifndef OV_PADS_H
#define OV_PADS_H

#include "imgui.h"

namespace ov {

enum class PadFamily : unsigned char {
    Generic, Xbox, Xbox360, PS3, PS4, PS5, SwitchPro, JoyConLeft, JoyConRight, JoyConPair, Keyboard, Count
};

/* which face button accepts: SouthAccepts as Xbox / PlayStation; EastAccepts
 * when a Nintendo pad reports its buttons by label (SDL2's default), so its
 * "A" (on the right) is the one that accepts */
enum class FaceLayout : unsigned char { SouthAccepts, EastAccepts };

enum class Glyph : unsigned char {
    None,
    South, East, West, North,
    L1, R1, L2, R2,
    LStick, RStick, L3, R3,
    DpadUp, DpadDown, DpadLeft, DpadRight, Dpad,
    Up, Down, Left, Right,
    Start, Select, Home, Capture, Touchpad,
    SL, SR,
    MouseLeft, MouseRight, MouseMiddle, Mouse,
    Count
};

const char *padFamilyName(PadFamily f);
/* SDL2's SDL_GameControllerType, by number */
PadFamily padFamilyFromSdl2Type(int sdlType);

/* the device in use (overlay.cpp keeps it up to date from SDL's events) */
PadFamily padFamily();
FaceLayout padLayout();
void setPadDevice(PadFamily f, FaceLayout l);   /* overlay.cpp, main thread */

/* ImGui's gamepad key (FaceDown = accept, as ImGui's nav) -> the glyph to show,
 * by the family and layout in use */
Glyph glyphForKey(ImGuiKey k);

struct GlyphStyle {
    ImU32 fill = 0, ink = 0;     /* the disc and what is on it */
    bool colour = false;         /* Xbox letters / PlayStation shapes in their usual colours */
    const char *label = nullptr; /* Keyboard: the key's name on the cap */
};

float buttonGlyphWidth(PadFamily family, Glyph glyph, float size, const GlyphStyle &style = GlyphStyle());
float drawButtonGlyph(ImDrawList *dl, PadFamily family, Glyph glyph, ImVec2 center, float size, const GlyphStyle &style = GlyphStyle());

} /* namespace ov */

#endif
