/**
 * ov_pads.cpp - the button glyphs (ov_pads.h).
 *
 * The drawing below is mkw-recomp's (runtime/ui/kit/pads/kit_pads.cpp, commit
 * 733fb204), under its MIT License:
 *
 *   Copyright (c) 2026 Adrià
 *   Permission is hereby granted, free of charge, to any person obtaining a copy
 *   of this software and associated documentation files (the "Software"), to deal
 *   in the Software without restriction, including without limitation the rights
 *   to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 *   copies of the Software, and to permit persons to whom the Software is
 *   furnished to do so, subject to the following conditions: The above copyright
 *   notice and this permission notice shall be included in all copies or
 *   substantial portions of the Software. THE SOFTWARE IS PROVIDED "AS IS",
 *   WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED.
 *
 * Changed here: glyphs only (no controller pictures), this overlay's fonts and
 * colours instead of the kit's theme, SDL2's controller types, a plain house
 * for Home. A glyph is designed 42 high.
 */
#include <float.h>
#include <math.h>
#include <string.h>
#include <atomic>
#include "ov_pads.h"
#include "overlay_theme.h"

namespace ov {

namespace {

std::atomic<int> gFamily{(int) PadFamily::Keyboard};
std::atomic<int> gLayout{(int) FaceLayout::SouthAccepts};

constexpr float kPi = 3.14159265f;
constexpr float kLine = 1.25f;   /* Bahnschrift: ImGui's size for a letter `em` high */

int segments(float r) { int n = (int) (r * 1.5f) + 12; return n < 12 ? 12 : n > 64 ? 64 : n; }

void roundLine(ImDrawList *dl, ImVec2 a, ImVec2 b, ImU32 col, float w)
{
    dl->AddLine(a, b, col, w);
    dl->AddCircleFilled(a, w / 2, col, 12);
    dl->AddCircleFilled(b, w / 2, col, 12);
}

bool isPlayStation(PadFamily f) { return f == PadFamily::PS3 || f == PadFamily::PS4 || f == PadFamily::PS5; }
bool isJoyCon(PadFamily f) { return f == PadFamily::JoyConLeft || f == PadFamily::JoyConRight; }
bool isSwitch(PadFamily f) { return f == PadFamily::SwitchPro || f == PadFamily::JoyConPair || isJoyCon(f); }
bool isMouse(Glyph g) { return g == Glyph::MouseLeft || g == Glyph::MouseRight || g == Glyph::MouseMiddle || g == Glyph::Mouse; }
float pill(float size) { return size * 68.0f / 42.0f; }

const char *lettering(PadFamily f, Glyph g)
{
    const bool ps = isPlayStation(f), sw = f == PadFamily::SwitchPro || f == PadFamily::JoyConPair;
    switch (g)
    {
        case Glyph::South: return ps || isJoyCon(f) ? nullptr : sw ? "B" : "A";
        case Glyph::East: return ps || isJoyCon(f) ? nullptr : sw ? "A" : "B";
        case Glyph::West: return ps || isJoyCon(f) ? nullptr : sw ? "Y" : "X";
        case Glyph::North: return ps || isJoyCon(f) ? nullptr : sw ? "X" : "Y";
        case Glyph::L1: return ps ? "L1" : sw ? "L" : isJoyCon(f) ? "SL" : "LB";
        case Glyph::R1: return ps ? "R1" : sw ? "R" : isJoyCon(f) ? "SR" : "RB";
        case Glyph::L2: return ps ? "L2" : sw ? "ZL" : f == PadFamily::JoyConLeft ? "L" : f == PadFamily::JoyConRight ? "R" : "LT";
        case Glyph::R2: return ps ? "R2" : sw ? "ZR" : f == PadFamily::JoyConLeft ? "ZL" : f == PadFamily::JoyConRight ? "ZR" : "RT";
        case Glyph::LStick: return "L";
        case Glyph::RStick: return "R";
        case Glyph::L3: return ps ? "L3" : isSwitch(f) ? "L" : "LS";
        case Glyph::R3: return ps ? "R3" : isSwitch(f) ? "R" : "RS";
        case Glyph::SL: return "SL";
        case Glyph::SR: return "SR";
        default: return nullptr;
    }
}

/* the overlay's own keys for the roles */
const char *defaultKey(Glyph g)
{
    switch (g)
    {
        case Glyph::South: return "Enter";
        case Glyph::East: return "Esc";
        case Glyph::West: return "X";
        case Glyph::North: return "F";
        case Glyph::L1: return "Q";
        case Glyph::R1: return "E";
        case Glyph::L2: return "Z";
        case Glyph::R2: return "C";
        case Glyph::Start: return "F1";
        case Glyph::Select: return "F2";
        default: return "";
    }
}

int direction(Glyph g)
{
    switch (g)
    {
        case Glyph::Up: case Glyph::DpadUp: return 0;
        case Glyph::Right: case Glyph::DpadRight: return 1;
        case Glyph::Down: case Glyph::DpadDown: return 2;
        case Glyph::Left: case Glyph::DpadLeft: return 3;
        default: return -1;
    }
}

const char *keyLabel(Glyph g, const GlyphStyle &st) { return st.label ? st.label : defaultKey(g); }

bool light(ImU32 c)
{
    const float r = (float) ((c >> IM_COL32_R_SHIFT) & 0xFF), g = (float) ((c >> IM_COL32_G_SHIFT) & 0xFF), b = (float) ((c >> IM_COL32_B_SHIFT) & 0xFF);
    return 0.299f * r + 0.587f * g + 0.114f * b > 140;
}

ImU32 argb(unsigned int c) { return IM_COL32((c >> 16) & 0xFF, (c >> 8) & 0xFF, c & 0xFF, (c >> 24) & 0xFF); }

unsigned int faceColour(PadFamily f, Glyph g, bool onLight)
{
    const int i = g == Glyph::South ? 0 : g == Glyph::East ? 1 : g == Glyph::West ? 2 : g == Glyph::North ? 3 : -1;
    if (i < 0) return 0;
    static const unsigned int xbox[2][4] = {{0xFF7DDB5B, 0xFFFF6A5E, 0xFF5CABFF, 0xFFFFCB3D}, {0xFF1B7A2A, 0xFFC4261C, 0xFF1A5DC2, 0xFF8F5C00}};
    static const unsigned int ps[2][4] = {{0xFF8FB8FF, 0xFFFF6A5E, 0xFFFF8FE8, 0xFF52DDAE}, {0xFF2F55B8, 0xFFC4261C, 0xFFB02E97, 0xFF0A7A60}};
    if (f == PadFamily::Xbox || f == PadFamily::Xbox360) return xbox[onLight][i];
    if (isPlayStation(f)) return ps[onLight][i];
    return 0;
}

struct Brush
{
    ImDrawList *dl = nullptr;
    ImVec2 c;
    float size = 42, u = 1;
    ImU32 fill = 0, ink = 0;

    ImVec2 at(float x, float y) const { return ImVec2(c.x + x * u, c.y + y * u); }
    void base(float w) const { dl->AddRectFilled(ImVec2(c.x - w / 2, c.y - size / 2), ImVec2(c.x + w / 2, c.y + size / 2), fill, size / 2); }
    float textWidth(const char *t, float em) const
    {
        return t && *t ? fontUi->CalcTextSizeA(em * u * kLine, FLT_MAX, 0, t).x : 0;
    }
    void letter(const char *t, float em, ImU32 col, float dy = 0) const
    {
        if (!t || !*t) return;
        const float px = em * u * kLine;
        const ImVec2 ts = fontUi->CalcTextSizeA(px, FLT_MAX, 0, t);
        dl->AddText(fontUi, px, ImVec2(c.x - ts.x / 2, c.y + dy * u - ts.y / 2), col, t);
    }
    void line(float x0, float y0, float x1, float y1, float w, ImU32 col) const { roundLine(dl, at(x0, y0), at(x1, y1), col, w * u); }
    void arrow(int dir, float tip, float baseD, float half, ImU32 col) const
    {
        const float s[4][2] = {{0, -1}, {1, 0}, {0, 1}, {-1, 0}};
        const float ax = s[dir][0], ay = s[dir][1];
        dl->AddTriangleFilled(at(ax * tip, ay * tip), at(ax * baseD - ay * half, ay * baseD + ax * half), at(ax * baseD + ay * half, ay * baseD - ax * half), col);
    }
    void bars(int n, float half, float gap, float w) const
    {
        for (int i = 0; i < n; ++i)
        {
            const float y = ((float) i - (float) (n - 1) / 2) * gap;
            dl->AddLine(at(-half, y), at(half, y), ink, w * u);
        }
    }
    void capsule(float cy, float hw, float hh) const { dl->AddRect(at(-hw, cy - hh), at(hw, cy + hh), ink, hw * u, 0, 2.8f * u); }
};

void keyCap(const Brush &b, float w, const char *label, int dir)
{
    const float half = 1.25f * b.u;
    b.dl->AddRectFilled(ImVec2(b.c.x - w / 2 + half, b.c.y - b.size / 2 + half), ImVec2(b.c.x + w / 2 - half, b.c.y + b.size / 2 - half), b.ink, (9 - 1.25f) * b.u);
    b.dl->AddRect(ImVec2(b.c.x - w / 2 + half, b.c.y - b.size / 2 + half), ImVec2(b.c.x + w / 2 - half, b.c.y + b.size / 2 - half), b.fill, (9 - 1.25f) * b.u, 0, 2.5f * b.u);
    if (label && *label) b.letter(label, 20, b.fill);
    else if (dir >= 0) b.arrow(dir, 8, -6, 8.5f, b.fill);
}

void mouseGlyph(const Brush &b, Glyph g)
{
    const float hw = 12.5f, top = -19.5f, bottom = 19.5f, split = -3, w = 2.5f * b.u;
    b.dl->AddRect(b.at(-hw, top), b.at(hw, bottom), b.fill, hw * b.u, 0, w);
    if (g == Glyph::MouseLeft || g == Glyph::MouseRight)
    {
        const float r = hw * b.u, side = g == Glyph::MouseLeft ? -1.0f : 1.0f;
        const ImVec2 arc = b.at(0, top + hw);
        b.dl->PathLineTo(b.at(0, split));
        b.dl->PathLineTo(b.at(0, top));
        if (side < 0) b.dl->PathArcTo(arc, r, -kPi / 2, -kPi, 16);
        else b.dl->PathArcTo(arc, r, -kPi / 2, 0, 16);
        b.dl->PathLineTo(b.at(side * hw, split));
        b.dl->PathFillConvex(b.fill);
    }
    b.dl->AddLine(b.at(-hw, split), b.at(hw, split), b.fill, w * 0.8f);
    if (g == Glyph::MouseMiddle)
        b.dl->AddRectFilled(b.at(-3.6f, top + 4), b.at(3.6f, split + 3.5f), b.fill, 3.6f * b.u);
    else
        b.dl->AddLine(b.at(0, top), b.at(0, split), b.fill, w * 0.8f);
}

void shape(const Brush &b, Glyph g, ImU32 col)
{
    const float w = 3 * b.u;
    switch (g)
    {
        case Glyph::South:
            b.line(-8, -8, 8, 8, 3, col);
            b.line(-8, 8, 8, -8, 3, col);
            break;
        case Glyph::East: b.dl->AddCircle(b.c, 9.5f * b.u, col, segments(9.5f * b.u), w); break;
        case Glyph::West: b.dl->AddRect(b.at(-8.5f, -8.5f), b.at(8.5f, 8.5f), col, 1.2f * b.u, 0, w); break;
        default:
        {
            const ImVec2 p[3] = {b.at(0, -10.5f), b.at(10.5f, 7.5f), b.at(-10.5f, 7.5f)};
            b.dl->AddPolyline(p, 3, col, ImDrawFlags_Closed, w);
            for (const ImVec2 &q : p) b.dl->AddCircleFilled(q, w / 2, col, 12);
            break;
        }
    }
}

void diamond(const Brush &b, Glyph g)
{
    const struct { Glyph glyph; float x, y; } at[4] = {{Glyph::South, 0, 1}, {Glyph::East, 1, 0}, {Glyph::West, -1, 0}, {Glyph::North, 0, -1}};
    const float d = 12.6f, r = 6.6f * b.u;
    for (const auto &o : at)
    {
        if (o.glyph == g) b.dl->AddCircleFilled(b.at(o.x * d, o.y * d), r, b.fill, segments(r));
        else b.dl->AddCircle(b.at(o.x * d, o.y * d), r - 1.1f * b.u, b.fill, segments(r), 2.2f * b.u);
    }
}

void stickGlyph(const Brush &b, const char *letter, bool pressed)
{
    b.dl->AddCircle(b.c, b.size / 2 - 1.5f * b.u, b.fill, segments(b.size / 2), 3 * b.u);
    b.dl->AddCircleFilled(b.c, b.size / 2 - 6.5f * b.u, b.fill, segments(b.size / 2));
    if (!pressed)
    {
        b.letter(letter, 22, b.ink);
        return;
    }
    b.letter(letter, 18, b.ink, -3.5f);
    b.arrow(2, 12.5f, 7.5f, 4.6f, b.ink);
}

} /* namespace */

const char *padFamilyName(PadFamily f)
{
    static const char *const n[] = { "Generic", "Xbox", "Xbox 360", "PS3", "PS4", "PS5", "Switch Pro",
                                     "Joy-Con (L)", "Joy-Con (R)", "Joy-Con pair", "Keyboard" };
    return (int) f < (int) PadFamily::Count ? n[(int) f] : "";
}

/* SDL2's SDL_GameControllerType (SDL_gamecontroller.h) */
PadFamily padFamilyFromSdl2Type(int t)
{
    switch (t)
    {
        case 1: return PadFamily::Xbox360;      /* SDL_CONTROLLER_TYPE_XBOX360 */
        case 2: return PadFamily::Xbox;         /* XBOXONE */
        case 3: return PadFamily::PS3;
        case 4: return PadFamily::PS4;
        case 5: return PadFamily::SwitchPro;    /* NINTENDO_SWITCH_PRO */
        case 7: return PadFamily::PS5;
        case 11: return PadFamily::JoyConLeft;  /* 2.24+ */
        case 12: return PadFamily::JoyConRight;
        case 13: return PadFamily::JoyConPair;
        default: return PadFamily::Generic;     /* UNKNOWN, VIRTUAL, Luna, Stadia, Shield... */
    }
}

PadFamily padFamily() { return (PadFamily) gFamily.load(); }
FaceLayout padLayout() { return (FaceLayout) gLayout.load(); }
void setPadDevice(PadFamily f, FaceLayout l) { gFamily.store((int) f); gLayout.store((int) l); }

Glyph glyphForKey(ImGuiKey k)
{
    const bool east = padLayout() == FaceLayout::EastAccepts;
    switch (k)
    {
        case ImGuiKey_GamepadFaceDown: return east ? Glyph::East : Glyph::South;    /* accept */
        case ImGuiKey_GamepadFaceRight: return east ? Glyph::South : Glyph::East;   /* back */
        case ImGuiKey_GamepadFaceLeft: return east ? Glyph::North : Glyph::West;
        case ImGuiKey_GamepadFaceUp: return east ? Glyph::West : Glyph::North;
        case ImGuiKey_GamepadL1: return Glyph::L1;
        case ImGuiKey_GamepadR1: return Glyph::R1;
        case ImGuiKey_GamepadL2: return Glyph::L2;
        case ImGuiKey_GamepadR2: return Glyph::R2;
        case ImGuiKey_GamepadL3: return Glyph::L3;
        case ImGuiKey_GamepadR3: return Glyph::R3;
        case ImGuiKey_GamepadStart: return Glyph::Start;
        case ImGuiKey_GamepadBack: return Glyph::Select;
        case ImGuiKey_GamepadDpadUp: return Glyph::DpadUp;
        case ImGuiKey_GamepadDpadDown: return Glyph::DpadDown;
        case ImGuiKey_GamepadDpadLeft: return Glyph::DpadLeft;
        case ImGuiKey_GamepadDpadRight: return Glyph::DpadRight;
        case ImGuiKey_GamepadLStickUp: case ImGuiKey_GamepadLStickDown:
        case ImGuiKey_GamepadLStickLeft: case ImGuiKey_GamepadLStickRight: return Glyph::LStick;
        case ImGuiKey_GamepadRStickUp: case ImGuiKey_GamepadRStickDown:
        case ImGuiKey_GamepadRStickLeft: case ImGuiKey_GamepadRStickRight: return Glyph::RStick;
        default: return Glyph::None;
    }
}

float buttonGlyphWidth(PadFamily family, Glyph glyph, float size, const GlyphStyle &style)
{
    if (glyph == Glyph::None || glyph == Glyph::Count) return 0;
    if (isMouse(glyph)) return size;
    const float u = size / 42;
    if (family == PadFamily::Keyboard)
    {
        const char *label = keyLabel(glyph, style);
        Brush b;
        b.u = u;
        const float tw = b.textWidth(label, 20) + 24 * u;
        return *label ? (tw > size ? tw : size) : size;
    }
    if (glyph == Glyph::Touchpad) return pill(size);
    if (glyph == Glyph::L3 || glyph == Glyph::R3 || glyph == Glyph::LStick || glyph == Glyph::RStick) return size;
    const char *letters = lettering(family, glyph);
    return letters && letters[1] ? pill(size) : size;
}

float drawButtonGlyph(ImDrawList *dl, PadFamily family, Glyph glyph, ImVec2 center, float size, const GlyphStyle &style)
{
    const float w = buttonGlyphWidth(family, glyph, size, style);
    if (!dl || w <= 0 || size <= 0) return w;
    Brush b;
    b.dl = dl, b.c = center, b.size = size, b.u = size / 42;
    b.fill = style.fill ? style.fill : INK;
    b.ink = style.ink ? style.ink : PAPER_LT;

    if (isMouse(glyph))
    {
        mouseGlyph(b, glyph);
        return w;
    }
    if (family == PadFamily::Keyboard)
    {
        keyCap(b, w, keyLabel(glyph, style), direction(glyph));
        return w;
    }
    const bool ps = isPlayStation(family), sw = isSwitch(family);
    const int dir = direction(glyph);
    switch (glyph)
    {
        case Glyph::South: case Glyph::East: case Glyph::West: case Glyph::North:
        {
            if (isJoyCon(family))
            {
                diamond(b, glyph);
                break;
            }
            b.base(w);
            const unsigned int usual = style.colour ? faceColour(family, glyph, light(b.fill)) : 0;
            const ImU32 col = usual ? argb(usual) : b.ink;
            if (ps) shape(b, glyph, col);
            else b.letter(lettering(family, glyph), 26, col);
            break;
        }
        case Glyph::L1: case Glyph::R1: case Glyph::L2: case Glyph::R2: case Glyph::SL: case Glyph::SR:
        {
            const char *t = lettering(family, glyph);
            b.base(w);
            b.letter(t, t[1] ? 22 : 26, b.ink);
            break;
        }
        case Glyph::LStick: case Glyph::RStick: stickGlyph(b, lettering(family, glyph), false); break;
        case Glyph::L3: case Glyph::R3:
            if (sw) stickGlyph(b, lettering(family, glyph), true);
            else { b.base(w); b.letter(lettering(family, glyph), 22, b.ink); }
            break;
        case Glyph::Up: case Glyph::Down: case Glyph::Left: case Glyph::Right:
            b.base(w);
            b.arrow(dir, 10, -7, 10, b.ink);
            break;
        case Glyph::DpadUp: case Glyph::DpadDown: case Glyph::DpadLeft: case Glyph::DpadRight: case Glyph::Dpad:
            dl->AddRectFilled(b.at(-20, -7), b.at(20, 7), b.fill, 3 * b.u);
            dl->AddRectFilled(b.at(-7, -20), b.at(7, 20), b.fill, 3 * b.u);
            if (dir >= 0)
            {
                const float s[4][2] = {{0, -1}, {1, 0}, {0, 1}, {-1, 0}};
                const float ax = s[dir][0], ay = s[dir][1], mx = ax * 12.5f, my = ay * 12.5f, hx = ax != 0 ? 5.0f : 4.2f, hy = ay != 0 ? 5.0f : 4.2f;
                dl->AddRectFilled(b.at(mx - hx, my - hy), b.at(mx + hx, my + hy), b.ink, 1.6f * b.u);
            }
            break;
        case Glyph::Start:
            b.base(w);
            if (sw)
            {
                b.line(-9, 0, 9, 0, 3.6f, b.ink);
                if (family != PadFamily::JoyConLeft) b.line(0, -9, 0, 9, 3.6f, b.ink);
            }
            else if (family == PadFamily::Xbox360 || family == PadFamily::PS3)
            {
                dl->AddCircle(center, 13.5f * b.u, b.ink, segments(13.5f * b.u), 2.4f * b.u);
                b.arrow(1, 7.5f, -4, 6.5f, b.ink);
            }
            else
            {
                b.bars(3, 9, 7, 3.2f);
            }
            break;
        case Glyph::Select:
            b.base(w);
            if (sw)
            {
                b.line(-9, 0, 9, 0, 3.6f, b.ink);
                if (family == PadFamily::JoyConRight) b.line(0, -9, 0, 9, 3.6f, b.ink);
            }
            else if (family == PadFamily::Xbox360)
            {
                dl->AddCircle(center, 13.5f * b.u, b.ink, segments(13.5f * b.u), 2.4f * b.u);
                b.arrow(3, 7.5f, -4, 6.5f, b.ink);
            }
            else if (family == PadFamily::PS3)
            {
                dl->AddRectFilled(b.at(-9, -5), b.at(9, 5), b.ink, 1.5f * b.u);
            }
            else if (ps)
            {
                b.capsule(4, 5, 7.5f);
                b.line(-7.5f, -6.5f, -10.5f, -10.5f, 2.4f, b.ink);
                b.line(0, -8, 0, -13, 2.4f, b.ink);
                b.line(7.5f, -6.5f, 10.5f, -10.5f, 2.4f, b.ink);
            }
            else
            {
                dl->AddRect(b.at(-4, -10), b.at(9, 1), b.ink, 2 * b.u, 0, 2.6f * b.u);
                dl->AddRectFilled(b.at(-9, -3), b.at(4, 8), b.fill, 2 * b.u);
                dl->AddRect(b.at(-9, -3), b.at(4, 8), b.ink, 2 * b.u, 0, 2.6f * b.u);
            }
            break;
        case Glyph::Home:   /* a house on a disc: no maker's mark */
            b.base(w);
            b.line(-10, -1, 0, -10, 2.6f, b.ink);
            b.line(0, -10, 10, -1, 2.6f, b.ink);
            b.line(-7, -3, -7, 9, 2.6f, b.ink);
            b.line(7, -3, 7, 9, 2.6f, b.ink);
            b.line(-7, 9, 7, 9, 2.6f, b.ink);
            break;
        case Glyph::Capture:
            b.base(w);
            if (sw)
            {
                dl->AddRect(b.at(-9, -9), b.at(9, 9), b.ink, 3 * b.u, 0, 2.6f * b.u);
                dl->AddCircleFilled(b.c, 4.2f * b.u, b.ink, 16);
            }
            else
            {
                b.line(-8.5f, 3, -8.5f, 9.5f, 2.8f, b.ink);
                b.line(-8.5f, 9.5f, 8.5f, 9.5f, 2.8f, b.ink);
                b.line(8.5f, 9.5f, 8.5f, 3, 2.8f, b.ink);
                b.line(0, 4, 0, -10, 2.8f, b.ink);
                b.line(-5, -5, 0, -10, 2.8f, b.ink);
                b.line(5, -5, 0, -10, 2.8f, b.ink);
            }
            break;
        case Glyph::Touchpad:
            dl->AddRectFilled(ImVec2(center.x - w / 2, center.y - 15 * b.u), ImVec2(center.x + w / 2, center.y + 15 * b.u), b.fill, 8 * b.u);
            dl->AddCircle(center, 7 * b.u, b.ink, 24, 2.2f * b.u);
            dl->AddCircleFilled(center, 2.4f * b.u, b.ink, 12);
            break;
        default: break;
    }
    return w;
}

} /* namespace ov */
