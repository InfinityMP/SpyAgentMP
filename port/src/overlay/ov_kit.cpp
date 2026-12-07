/**
 * ov_kit.cpp - see ov_kit.h.
 *
 * Requests come from any thread into a pending list under a mutex; the render
 * thread takes them in at the start of drawLayers and owns everything after
 * that. Answers go back through the same mutex.
 */
#include <SDL.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <algorithm>
#include <string>
#include <vector>
#include "ov_kit.h"
#include "ov_pads.h"
#include "overlay_theme.h"

namespace ov {

ImU32 alpha(ImU32 c, float a)
{
    const int A = (int) (((c >> IM_COL32_A_SHIFT) & 0xFF) * (a < 0 ? 0 : a > 1 ? 1 : a));
    return (c & ~IM_COL32_A_MASK) | ((ImU32) A << IM_COL32_A_SHIFT);
}

namespace {

const float kPi = 3.14159265f;

enum Kind { K_TOAST, K_POPUP, K_SIDEBAR };

struct Item
{
    int id = 0;
    Kind kind = K_TOAST;
    /* copies of the request (the caller's strings may be gone) */
    std::string title, text, holdLabel;
    std::vector<std::string> labels, hints;
    std::vector<bool> primary, enabled;
    ToastDesc toast;
    PopupDesc popup;
    SidebarDesc side;
    /* render thread */
    double born = -1.0;      /* ImGui time it first drew */
    double holdSince = -1.0;
    double closing = -1.0;   /* ImGui time it started to leave */
    int answer = -1;
    bool focused = false;
};

SDL_mutex *gLock;
std::vector<Item> gPending;     /* asked for, not yet taken in by the render thread */
std::vector<int> gDismissed;
struct Answer { int id, value; };
std::vector<Answer> gAnswers;
int gNextId = 1;
SDL_atomic_t gWants;            /* popups / sidebars up or pending: input goes to the kit */
SDL_atomic_t gVisible;          /* anything at all to draw */

std::vector<Item> gLive;        /* render thread */

void lock()
{
    if (gLock == nullptr)
    {
        gLock = SDL_CreateMutex();   /* first use: the main or sim thread, before any frame */
    }
    SDL_LockMutex(gLock);
}

void unlock()
{
    SDL_UnlockMutex(gLock);
}

int enqueue(Item &it)
{
    lock();
    it.id = gNextId++;
    if (it.kind != K_TOAST)
    {
        SDL_AtomicAdd(&gWants, 1);
    }
    SDL_AtomicSet(&gVisible, 1);
    gPending.push_back(it);
    unlock();
    return it.id;
}

void answer(Item &it, int value)
{
    if (it.closing >= 0.0)
    {
        return;
    }
    it.answer = value;
    it.closing = ImGui::GetTime();
    lock();
    gAnswers.push_back({ it.id, value });
    if (gAnswers.size() > 64)
    {
        gAnswers.erase(gAnswers.begin());   /* nobody read them */
    }
    unlock();
}

float ease(float t)
{
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    return 1.0f - (1.0f - t) * (1.0f - t) * (1.0f - t);
}

/* how far in (0..1) an item is: in over 0.22 s, out over 0.18 s */
float presence(const Item &it, double now)
{
    if (it.closing >= 0.0)
    {
        return 1.0f - ease((float) ((now - it.closing) / 0.18));
    }
    return ease((float) ((now - it.born) / 0.22));
}

/* a keyboard key's name on a cap: short, as printed on keys */
const char *keyCapName(ImGuiKey k)
{
    switch (k)
    {
        case ImGuiKey_Enter: return "Enter";
        case ImGuiKey_Escape: return "Esc";
        case ImGuiKey_Space: return "Space";
        case ImGuiKey_Tab: return "Tab";
        case ImGuiKey_Backspace: return "Bksp";
        default: return ImGui::GetKeyName(k);
    }
}
/* ---- toasts ---------------------------------------------------------------------------- */

void drawToasts(double now)
{
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    const ImVec2 disp = ImGui::GetIO().DisplaySize;
    float stackY[6] = { 0, 0, 0, 0, 0, 0 };
    const float margin = S(28);

    for (Item &it : gLive)
    {
        if (it.kind != K_TOAST)
        {
            continue;
        }
        const ToastDesc &d = it.toast;
        const bool hasRing = d.holdSeconds > 0.0f;

        /* hold: the key or the pad button, held for its time */
        if (hasRing && it.closing < 0.0)
        {
            const bool down = (d.hold.key != ImGuiKey_None && held(d.hold.key))
                           || (d.hold.pad != ImGuiKey_None && held(d.hold.pad));
            if (down)
            {
                if (it.holdSince < 0.0) it.holdSince = now;
                if (now - it.holdSince >= d.holdSeconds) answer(it, 1);
            }
            else
            {
                it.holdSince = -1.0;
            }
        }
        if (it.closing < 0.0 && now - it.born > d.seconds)
        {
            answer(it, -2);
        }

        const float p = presence(it, now);
        const float w = S(440);
        const float pad = S(16);
        const float imgW = d.image ? S(d.imageSize.x > 0 ? d.imageSize.x : 64) : 0.0f;
        const float textW = w - pad * 2 - (imgW > 0 ? imgW + pad : 0) - (hasRing ? S(64) : 0);
        const ImVec2 titleSz = it.title.empty() ? ImVec2(0, 0) : fontUi->CalcTextSizeA(S(16), FLT_MAX, 0, it.title.c_str());
        const ImVec2 textSz = fontType->CalcTextSizeA(S(20), FLT_MAX, textW, it.text.c_str());
        const bool hasShortcut = d.shortcutPadCount > 0 || d.shortcutKey != ImGuiKey_None;
        const float scH = S(30);
        float h = pad * 2 + (hasShortcut ? fmaxf(textSz.y, scH) : textSz.y) + (titleSz.y > 0 ? titleSz.y + S(4) : 0);
        if (imgW > 0) h = fmaxf(h, pad * 2 + S(d.imageSize.y > 0 ? d.imageSize.y : 64));
        if (hasRing) h = fmaxf(h, S(84));

        const int c = (int) d.corner;
        const bool right = c == TOP_RIGHT || c == BOTTOM_RIGHT;
        const bool centre = c == TOP_CENTRE || c == BOTTOM_CENTRE;
        const bool bottom = c == BOTTOM_RIGHT || c == BOTTOM_LEFT || c == BOTTOM_CENTRE;
        float x = centre ? (disp.x - w) * 0.5f : right ? disp.x - margin - w : margin;
        /* slides in from its edge */
        if (centre) { /* drops in */ }
        else if (right) x += (1.0f - p) * (w + margin);
        else x -= (1.0f - p) * (w + margin);
        float y = bottom ? disp.y - margin - stackY[c] - h : margin + stackY[c];
        if (centre) y += (bottom ? 1.0f : -1.0f) * (1.0f - p) * S(40);
        stackY[c] += (h + S(12)) * p;

        const ImVec2 a(x, y), b(x + w, y + h);
        dl->AddRectFilled(ImVec2(a.x + S(6), a.y + S(8)), ImVec2(b.x + S(6), b.y + S(8)), alpha(IM_COL32(0, 0, 0, 120), p));
        dl->AddRectFilled(a, b, alpha(PAPER_LT, p));
        dl->AddRectFilled(a, ImVec2(a.x + S(7), b.y), alpha(d.accent ? d.accent : GOLD, p));
        dl->AddRect(a, b, alpha(PAPER_EDGE, p), 0, 0, S(1.5f));

        float tx = a.x + pad + S(6);
        if (d.image)
        {
            const float ih = S(d.imageSize.y > 0 ? d.imageSize.y : 64);
            dl->AddImage(d.image, ImVec2(tx, a.y + (h - ih) * 0.5f), ImVec2(tx + imgW, a.y + (h - ih) * 0.5f + ih),
                         ImVec2(0, 0), ImVec2(1, 1), alpha(IM_COL32_WHITE, p));
            tx += imgW + pad;
        }
        float ty = a.y + pad;
        if (!it.title.empty())
        {
            dl->AddText(fontUi, S(16), ImVec2(tx, ty), alpha(INK_DIM, p), it.title.c_str());
            ty += titleSz.y + S(4);
        }
        if (hasShortcut)
        {   /* the keys, as the device in use shows them: [BACK] + [START], or [F1] */
            GlyphStyle gst;
            gst.fill = alpha(INK, p);
            gst.ink = alpha(PAPER_LT, p);
            const PadFamily fam = padFamily();
            const bool kb = fam == PadFamily::Keyboard || d.shortcutPadCount == 0;
            float gx = tx;
            const float cy = ty + scH * 0.5f;
            if (kb && d.shortcutKey != ImGuiKey_None)
            {
                gst.label = keyCapName(d.shortcutKey);
                const float gw = buttonGlyphWidth(PadFamily::Keyboard, Glyph::South, scH, gst);
                drawButtonGlyph(dl, PadFamily::Keyboard, Glyph::South, ImVec2(gx + gw * 0.5f, cy), scH, gst);
                gx += gw;
            }
            else
            {
                const PadFamily pf = kb ? PadFamily::Xbox : fam;
                for (int i = 0; i < d.shortcutPadCount; i++)
                {
                    if (i > 0)
                    {
                        const ImVec2 ps = fontUi->CalcTextSizeA(S(22), FLT_MAX, 0, "+");
                        dl->AddText(fontUi, S(22), ImVec2(gx + S(6), cy - ps.y * 0.5f), alpha(INK, p), "+");
                        gx += ps.x + S(12);
                    }
                    const Glyph g = glyphForKey(d.shortcutPad[i]);
                    const float gw = buttonGlyphWidth(pf, g, scH, gst);
                    drawButtonGlyph(dl, pf, g, ImVec2(gx + gw * 0.5f, cy), scH, gst);
                    gx += gw;
                }
            }
            /* the words on the same line: "[L3] + [R3]  opens the overlay" */
            dl->AddText(fontType, S(20), ImVec2(gx + S(10), cy - textSz.y * 0.5f), alpha(INK, p), it.text.c_str(), nullptr, textW - (gx - tx));
        }
        else
        {
            dl->AddText(fontType, S(20), ImVec2(tx, ty), alpha(INK, p), it.text.c_str(), nullptr, textW);
        }

        if (hasRing)
        {
            const ImVec2 rc(b.x - S(42), a.y + h * 0.5f - S(6));
            const float r = S(22);
            const float frac = it.holdSince >= 0.0 ? (float) ((now - it.holdSince) / d.holdSeconds) : 0.0f;
            dl->AddCircle(rc, r, alpha(IM_COL32(38, 32, 22, 60), p), 40, S(5));
            if (frac > 0.0f)
            {
                dl->PathArcTo(rc, r, -kPi * 0.5f, -kPi * 0.5f + 2.0f * kPi * (frac > 1 ? 1 : frac), 40);
                dl->PathStroke(alpha(STAMP, p), 0, S(5));
            }
            {   /* the button to hold, as the device in use shows it */
                GlyphStyle gst;
                gst.fill = alpha(INK, p);
                gst.ink = alpha(PAPER_LT, p);
                const bool kb = padFamily() == PadFamily::Keyboard || d.hold.pad == ImGuiKey_None;
                if (kb && d.hold.key != ImGuiKey_None)
                {
                    gst.label = keyCapName(d.hold.key);
                    drawButtonGlyph(dl, PadFamily::Keyboard, Glyph::South, rc, S(26), gst);
                }
                else
                {
                    drawButtonGlyph(dl, kb ? PadFamily::Xbox : padFamily(), glyphForKey(d.hold.pad), rc, S(26), gst);
                }
            }
            if (!it.holdLabel.empty())
            {
                const ImVec2 ls = fontUi->CalcTextSizeA(S(14), FLT_MAX, 0, it.holdLabel.c_str());
                dl->AddText(fontUi, S(14), ImVec2(rc.x - ls.x * 0.5f, rc.y + r + S(4)), alpha(INK_DIM, p), it.holdLabel.c_str());
            }
        }
    }
}

/* ---- popups ----------------------------------------------------------------------------- */

bool stampLike(const char *label, bool primary, float w)
{
    if (primary)
    {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(STAMP));
        ImGui::PushStyleColor(ImGuiCol_Border, ImGui::ColorConvertU32ToFloat4(STAMP));
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, S(3));
    }
    const bool hit = ImGui::Button(label, ImVec2(w, S(52)));
    if (primary)
    {
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(2);
    }
    return hit;
}

void drawPopup(Item &it, double now, bool topmost)
{
    const PopupDesc &d = it.popup;
    const ImVec2 disp = ImGui::GetIO().DisplaySize;
    const float p = presence(it, now);
    const float w = d.size.x > 0 ? S(d.size.x) : S(640);

    ImGui::GetBackgroundDrawList();   /* (the shade is drawn by the window below) */
    ImGui::SetNextWindowPos(ImVec2(disp.x * d.anchor.x, disp.y * d.anchor.y + (1.0f - p) * S(30)), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(w, d.size.y > 0 ? S(d.size.y) : 0.0f));
    ImGui::SetNextWindowBgAlpha(0.0f);
    if (topmost && !it.focused)
    {
        ImGui::SetNextWindowFocus();
    }
    char name[32];
    snprintf(name, sizeof(name), "##ovpopup%d", it.id);
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, p);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(32), S(28)));
    ImGui::Begin(name, nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings
                                | ImGuiWindowFlags_AlwaysAutoResize * (d.size.y <= 0));
    ImDrawList *dl = ImGui::GetWindowDrawList();
    const ImVec2 wp = ImGui::GetWindowPos(), ws = ImGui::GetWindowSize();
    ImGui::GetBackgroundDrawList()->AddRectFilled(ImVec2(0, 0), disp, alpha(IM_COL32(8, 10, 6, 150), p));
    dl->AddRectFilled(ImVec2(wp.x + S(10), wp.y + S(12)), ImVec2(wp.x + ws.x + S(10), wp.y + ws.y + S(12)), alpha(IM_COL32(0, 0, 0, 120), p));
    dl->AddRectFilled(wp, ImVec2(wp.x + ws.x, wp.y + ws.y), alpha(PAPER_LT, p));
    dl->AddRect(wp, ImVec2(wp.x + ws.x, wp.y + ws.y), alpha(PAPER_EDGE, p), 0, 0, S(2));
    dl->AddRectFilled(wp, ImVec2(wp.x + ws.x, wp.y + S(6)), alpha(GOLD, p));
    paperClip(dl, ImVec2(wp.x + S(24), wp.y - S(16)), S(56));

    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + w - S(64));
    if (!it.title.empty())
    {
        ImGui::PushFont(fontUi, S(30));
        ImGui::TextUnformatted(it.title.c_str());
        ImGui::PopFont();
        ImGui::Dummy(ImVec2(0, S(6)));
    }
    if (d.image)
    {
        const ImVec2 is(S(d.imageSize.x), S(d.imageSize.y));
        ImGui::SetCursorPosX((w - is.x) * 0.5f);
        ImGui::Image(d.image, is);
        ImGui::Dummy(ImVec2(0, S(6)));
    }
    if (!it.text.empty())
    {
        ImGui::PushFont(fontType, S(21));
        ImGui::TextWrapped("%s", it.text.c_str());
        ImGui::PopFont();
    }
    ImGui::PopTextWrapPos();
    ImGui::Dummy(ImVec2(0, S(14)));

    const int n = d.buttonCount;
    if (n > 0)
    {
        const float bw = (w - S(64) - S(12) * (float) (n - 1)) / (float) n;
        for (int i = 0; i < n; i++)
        {
            if (i > 0) ImGui::SameLine(0, S(12));
            ImGui::PushID(i);
            if (topmost && !it.focused && (d.buttons[i].primary || i == 0))
            {
                ImGui::SetKeyboardFocusHere();   /* the pad starts on the main answer */
                it.focused = true;
            }
            if (stampLike(it.labels[i].c_str(), it.primary[i], bw) && it.closing < 0.0)
            {
                answer(it, i);
            }
            ImGui::PopID();
        }
    }
    it.focused = true;
    if (topmost && it.closing < 0.0 && d.cancelButton >= 0
        && (ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false)))
    {
        answer(it, d.cancelButton);
    }
    ImGui::End();
    ImGui::PopStyleVar(2);
}

/* ---- sidebar ------------------------------------------------------------------------------ */

void drawSidebar(Item &it, double now, bool topmost)
{
    const SidebarDesc &d = it.side;
    const ImVec2 disp = ImGui::GetIO().DisplaySize;
    const float p = presence(it, now);
    const float w = S(d.width);
    const float x = d.right ? disp.x - w * p : -w + w * p;

    ImGui::GetBackgroundDrawList()->AddRectFilled(ImVec2(0, 0), disp, alpha(IM_COL32(8, 10, 6, 120), p));
    ImGui::SetNextWindowPos(ImVec2(x, 0));
    ImGui::SetNextWindowSize(ImVec2(w, disp.y));
    if (topmost && !it.focused)
    {
        ImGui::SetNextWindowFocus();
    }
    char name[32];
    snprintf(name, sizeof(name), "##ovside%d", it.id);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(30), S(40)));
    ImGui::SetNextWindowBgAlpha(0.0f);
    ImGui::Begin(name, nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
    ImDrawList *dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(ImVec2(x, 0), ImVec2(x + w, disp.y), PAPER);
    dl->AddLine(ImVec2(d.right ? x : x + w, 0), ImVec2(d.right ? x : x + w, disp.y), PAPER_EDGE, S(3));
    dl->AddRectFilled(ImVec2(x, 0), ImVec2(x + w, S(6)), GOLD);

    ImGui::PushFont(fontUi, S(30));
    ImGui::TextUnformatted(it.title.c_str());
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(0, S(10)));
    for (int i = 0; i < d.itemCount; i++)
    {
        ImGui::PushID(i);
        ImGui::BeginDisabled(!it.enabled[i]);
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const float rowH = it.hints[i].empty() ? S(48) : S(70);
        if (topmost && !it.focused && i == 0)
        {
            ImGui::SetKeyboardFocusHere();
        }
        if (ImGui::Selectable("##row", false, 0, ImVec2(w - S(60), rowH)) && it.closing < 0.0)
        {
            answer(it, i);
        }
        dl->AddText(fontUi, S(24), ImVec2(at.x + S(12), at.y + S(10)), INK, it.labels[i].c_str());
        if (!it.hints[i].empty())
        {
            dl->AddText(fontType, S(17), ImVec2(at.x + S(12), at.y + S(40)), INK_DIM, it.hints[i].c_str());
        }
        ImGui::EndDisabled();
        ImGui::PopID();
    }
    it.focused = true;
    if (topmost && it.closing < 0.0
        && (ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false)))
    {
        answer(it, -2);
    }
    ImGui::End();
    ImGui::PopStyleVar();
}

void takeIn(double now)
{
    lock();
    for (Item &it : gPending)
    {
        it.born = now;
        gLive.push_back(it);
    }
    gPending.clear();
    for (int id : gDismissed)
    {
        for (Item &it : gLive)
        {
            if (it.id == id && it.closing < 0.0)
            {
                it.closing = now;
                gAnswers.push_back({ id, -2 });
            }
        }
    }
    gDismissed.clear();
    unlock();
}

void copyStrings(Item &it, const char *title, const char *text, const char *holdLabel)
{
    it.title = title ? title : "";
    it.text = text ? text : "";
    it.holdLabel = holdLabel ? holdLabel : "";
}

} /* namespace */

int toast(const ToastDesc &d)
{
    Item it;
    it.kind = K_TOAST;
    it.toast = d;
    copyStrings(it, d.title, d.text, d.holdLabel);
    if (d.holdSeconds > 0.0f && it.toast.seconds < d.holdSeconds + 2.0f)
    {
        it.toast.seconds = d.holdSeconds + 8.0f;   /* time to reach the button */
    }
    return enqueue(it);
}

int popup(const PopupDesc &d)
{
    Item it;
    it.kind = K_POPUP;
    it.popup = d;
    copyStrings(it, d.title, d.text, nullptr);
    for (int i = 0; i < d.buttonCount && i < 4; i++)
    {
        it.labels.push_back(d.buttons[i].label ? d.buttons[i].label : "");
        it.primary.push_back(d.buttons[i].primary);
    }
    it.popup.buttonCount = (int) it.labels.size();
    return enqueue(it);
}

int sidebar(const SidebarDesc &d)
{
    Item it;
    it.kind = K_SIDEBAR;
    it.side = d;
    copyStrings(it, d.title, nullptr, nullptr);
    for (int i = 0; i < d.itemCount && i < 16; i++)
    {
        it.labels.push_back(d.items[i].label ? d.items[i].label : "");
        it.hints.push_back(d.items[i].hint ? d.items[i].hint : "");
        it.enabled.push_back(d.items[i].enabled);
    }
    it.side.itemCount = (int) it.labels.size();
    return enqueue(it);
}

void dismiss(int id)
{
    lock();
    gDismissed.push_back(id);
    unlock();
}

int result(int id)
{
    int v = -1;
    lock();
    for (size_t i = 0; i < gAnswers.size(); i++)
    {
        if (gAnswers[i].id == id)
        {
            v = gAnswers[i].value;
            gAnswers.erase(gAnswers.begin() + (long) i);
            break;
        }
    }
    unlock();
    return v;
}

bool capturing()
{
    return SDL_AtomicGet(&gWants) > 0;
}

bool anyVisible()
{
    return SDL_AtomicGet(&gVisible) != 0;
}

void drawLayers(bool overlayOpen)
{
    (void) overlayOpen;
    const double now = ImGui::GetTime();
    takeIn(now);

    /* the topmost modal (the last asked for) takes the input */
    int top = -1;
    for (int i = (int) gLive.size() - 1; i >= 0; i--)
    {
        if (gLive[i].kind != K_TOAST && gLive[i].closing < 0.0)
        {
            top = i;
            break;
        }
    }
    for (int i = 0; i < (int) gLive.size(); i++)
    {
        Item &it = gLive[i];
        if (it.kind == K_SIDEBAR) drawSidebar(it, now, i == top);
    }
    for (int i = 0; i < (int) gLive.size(); i++)
    {
        Item &it = gLive[i];
        if (it.kind == K_POPUP) drawPopup(it, now, i == top);
    }
    drawToasts(now);

    /* gone once they have left */
    int modals = 0;
    for (size_t i = 0; i < gLive.size();)
    {
        Item &it = gLive[i];
        if (it.closing >= 0.0 && now - it.closing > 0.2)
        {
            gLive.erase(gLive.begin() + (long) i);
            continue;
        }
        if (it.kind != K_TOAST && it.closing < 0.0) modals++;
        i++;
    }
    lock();
    SDL_AtomicSet(&gWants, modals + (int) std::count_if(gPending.begin(), gPending.end(), [](const Item &p) { return p.kind != K_TOAST; }));
    SDL_AtomicSet(&gVisible, !gLive.empty() || !gPending.empty());
    unlock();
}

/* ---- page helpers -------------------------------------------------------------------------- */

float prompt(ImDrawList *dl, ImVec2 pos, ImGuiKey pad, const char *label, float height, ImU32 fill, ImU32 ink, ImU32 text)
{
    /* the glyph of the device in use: the pad's button, or the key that does the same */
    const PadFamily fam = padFamily();
    const Glyph g = glyphForKey(pad);
    GlyphStyle st;
    st.fill = fill ? fill : INK;
    st.ink = ink ? ink : PAPER_LT;
    const float gw = buttonGlyphWidth(fam, g, height, st);
    drawButtonGlyph(dl, fam, g, ImVec2(pos.x + gw * 0.5f, pos.y + height * 0.5f), height, st);
    float x = pos.x + gw;
    if (label != nullptr && label[0] != '\0')
    {
        const float fs = height * 0.72f;
        const ImVec2 ls = fontUi->CalcTextSizeA(fs, FLT_MAX, 0, label);
        dl->AddText(fontUi, fs, ImVec2(x + S(8), pos.y + (height - ls.y) * 0.5f), text ? text : INK, label);
        x += S(8) + ls.x;
    }
    return x - pos.x;
}
bool tabStrip(const char *const *labels, int count, int *current, float width)
{
    ImDrawList *dl = ImGui::GetWindowDrawList();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float h = S(52);
    const int before = *current;

    const bool many = count > 1;   /* one tab: no LB / RB, nothing to switch */
    if (many && !ImGui::IsAnyItemActive() && !capturing() && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId))
    {
        if (ImGui::IsKeyPressed(ImGuiKey_GamepadL1, false) || ImGui::IsKeyPressed(ImGuiKey_Q, false) || (ImGui::IsKeyDown(ImGuiMod_Ctrl) && ImGui::IsKeyDown(ImGuiMod_Shift) && ImGui::IsKeyPressed(ImGuiKey_Tab, false)))
        {
            *current = (*current + count - 1) % count;
        }
        else if (ImGui::IsKeyPressed(ImGuiKey_GamepadR1, false) || ImGui::IsKeyPressed(ImGuiKey_E, false) || (ImGui::IsKeyDown(ImGuiMod_Ctrl) && ImGui::IsKeyPressed(ImGuiKey_Tab, false)))
        {
            *current = (*current + 1) % count;
        }
    }

    const float glyphH = S(30);
    float x0 = at.x, x1 = at.x + width;
    if (many)
    {
        const float lbW = prompt(dl, ImVec2(at.x, at.y + (h - glyphH) * 0.5f), ImGuiKey_GamepadL1, nullptr, glyphH);
        const float rbX = at.x + width - S(52);
        prompt(dl, ImVec2(rbX, at.y + (h - glyphH) * 0.5f), ImGuiKey_GamepadR1, nullptr, glyphH);
        x0 = at.x + lbW + S(20);
        x1 = rbX - S(20);
    }
    const float tw = (x1 - x0) / (float) count;
    for (int i = 0; i < count; i++)
    {
        const ImVec2 a(x0 + tw * (float) i, at.y), b(a.x + tw, at.y + h);
        const bool on = i == *current;
        ImGui::SetCursorScreenPos(a);
        ImGui::PushID(i);
        if (ImGui::InvisibleButton("tab", ImVec2(tw, h), ImGuiButtonFlags_None))
        {
            *current = i;
        }
        const bool hov = ImGui::IsItemHovered();
        ImGui::PopID();
        const ImVec2 ts = fontUi->CalcTextSizeA(S(24), FLT_MAX, 0, labels[i]);
        if (on)
        {
            dl->AddRectFilled(ImVec2(a.x + S(6), b.y - S(5)), ImVec2(b.x - S(6), b.y), STAMP);
        }
        else if (hov)
        {
            dl->AddRectFilled(ImVec2(a.x + S(6), b.y - S(3)), ImVec2(b.x - S(6), b.y), alpha(INK, 0.3f));
        }
        dl->AddText(fontUi, S(24), ImVec2(a.x + (tw - ts.x) * 0.5f, a.y + (h - ts.y) * 0.5f - S(2)), on ? INK : INK_DIM, labels[i]);
    }
    dl->AddLine(ImVec2(at.x, at.y + h), ImVec2(at.x + width, at.y + h), alpha(INK, 0.25f), S(1));
    ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + h + S(14)));
    ImGui::Dummy(ImVec2(width, 0));
    return *current != before;
}

} /* namespace ov */
