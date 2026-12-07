/**
 * ov_osk.cpp - the on-screen keyboard (ov_osk.h).
 *
 * Its layouts, filters, cursor and paste follow Metroid-Dread-Recomp's
 * runtime/dread_ui/osk.cpp (commits d4232e3, 4a1eb9f, 783210f, same author).
 * The keys are ImGui buttons in a modal popup, so ImGui's gamepad and keyboard
 * navigation move between them; they are drawn as a typewriter's: round keys
 * for the characters, a red rim on the one picked.
 */
#include <float.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <string>
#include <vector>
#include "imgui.h"
#include "imgui_internal.h"
#include "ov_osk.h"
#include "ov_kit.h"
#include "ov_pads.h"
#include "overlay_theme.h"

namespace ov {

namespace {

enum { K_SHIFT = -1, K_SYM = -2, K_BS = -3, K_DONE = -4, K_ABC = -5, K_PAD = -6, K_PASTE = -7 };
struct Key { const char *label; int code; float w; };
enum Mode { M_LETTERS, M_SYMBOLS, M_PAD };
typedef std::vector<std::vector<Key>> Layout;

const char *const kPopup = "##ov_osk";

/* the game has its own toupper (src/str.c): the CRT's would clash at link time */
bool alnum(unsigned c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
unsigned upper(unsigned c) { return c >= 'a' && c <= 'z' ? c - 32 : c; }

Layout letters(int filter)
{
    Layout L(5);
    for (const char *c = "1234567890-"; *c; c++) L[0].push_back({nullptr, *c, 1});
    for (const char *c = "qwertyuiop/"; *c; c++) L[1].push_back({nullptr, *c, 1});
    for (const char *c = "asdfghjkl:"; *c; c++) L[2].push_back({nullptr, *c, 1});
    L[3].push_back({"SHIFT", K_SHIFT, 1.5f});
    for (const char *c = "zxcvbnm."; *c; c++) L[3].push_back({nullptr, *c, 1});
    L[3].push_back({"DEL", K_BS, 1.5f});
    L[4] = {{filter == OSK_HOSTPORT ? "123" : "#+=", filter == OSK_HOSTPORT ? K_PAD : K_SYM, 2},
            {"PASTE", K_PASTE, 2}, {"SPACE", ' ', 5}, {"DONE", K_DONE, 2}};
    return L;
}

Layout symbols()
{
    Layout L(5);
    for (const char *c = "1234567890"; *c; c++) L[0].push_back({nullptr, *c, 1});
    for (const char *c = "!@#$%^&*()"; *c; c++) L[1].push_back({nullptr, *c, 1});
    for (const char *c = "-_=+[]{};:"; *c; c++) L[2].push_back({nullptr, *c, 1});
    for (const char *c = "'\",./?<>\\"; *c; c++) L[3].push_back({nullptr, *c, 1});
    L[3].push_back({"DEL", K_BS, 1});
    L[4] = {{"ABC", K_ABC, 2}, {"PASTE", K_PASTE, 2}, {"SPACE", ' ', 4}, {"DONE", K_DONE, 2}};
    return L;
}

Layout keypad(int filter)
{
    Layout L(5);
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++) L[r].push_back({nullptr, '1' + r * 3 + c, 1});
    if (filter == OSK_HOSTPORT) L[3] = {{nullptr, ':', 1}, {nullptr, '0', 1}, {nullptr, '.', 1}};
    else L[3] = {{nullptr, '-', 1}, {nullptr, '0', 1}, {nullptr, '.', 1}};
    if (filter == OSK_HOSTPORT) L[4] = {{"ABC", K_ABC, 0.75f}, {"PASTE", K_PASTE, 0.75f}, {"DEL", K_BS, 0.75f}, {"DONE", K_DONE, 0.75f}};
    else L[4] = {{"PASTE", K_PASTE, 1}, {"DEL", K_BS, 1}, {"DONE", K_DONE, 1}};
    return L;
}

bool allowed(unsigned ch, int filter)
{
    if (ch < 32 || ch == 127) return false;
    const bool an = alnum(ch);
    switch (filter)
    {
        case OSK_NAME: return ch != ' ';   /* the agent's name: no blanks, as its field */
        case OSK_HOSTPORT: return an || ch == '.' || ch == ':' || ch == '-' || ch == '[' || ch == ']';
        case OSK_NUMBER: return (ch >= '0' && ch <= '9') || ch == '.' || ch == '-';
    }
    return true;
}

struct State
{
    bool open = false, wantOpen = false, shift = false, focusFirst = false;
    ImGuiID id = 0;
    std::string label, text;
    int cap = 0, filter = 0;
    Mode mode = M_LETTERS;
    int result = 0;   /* 1 DONE, 2 left keeping the text */
    int cur = 0;
    double tOpen = 0;
} K;

Layout layout() { return K.mode == M_PAD ? keypad(K.filter) : K.mode == M_SYMBOLS ? symbols() : letters(K.filter); }
float rowWidth(const std::vector<Key> &row) { float x = 0; for (auto &k : row) x += k.w; return x; }

bool keyOk(const Key &k)
{
    if (k.code >= 32) return allowed((unsigned) k.code, K.filter);
    if (k.code == K_SYM) return K.filter == OSK_ANY || K.filter == OSK_NAME;
    return true;
}

std::string keyText(const Key &k)
{
    if (k.label) return k.label;
    char c = (char) k.code;
    if (K.shift) c = (char) upper((unsigned char) c);
    return std::string(1, c);
}

void close(int result)
{
    K.result = result;
    K.open = false;
    ImGui::CloseCurrentPopup();
}

void typeChar(unsigned ch)
{
    if (!allowed(ch, K.filter)) return;
    char u[5] = {};
    int n;
    if (ch < 0x80) { u[0] = (char) ch; n = 1; }
    else if (ch < 0x800) { u[0] = (char) (0xC0 | ch >> 6); u[1] = (char) (0x80 | (ch & 63)); n = 2; }
    else { u[0] = (char) (0xE0 | ch >> 12); u[1] = (char) (0x80 | (ch >> 6 & 63)); u[2] = (char) (0x80 | (ch & 63)); n = 3; }
    if ((int) (K.text.size() + n) > K.cap - 1) return;
    if (K.cur < 0 || K.cur > (int) K.text.size()) K.cur = (int) K.text.size();
    K.text.insert((size_t) K.cur, u, (size_t) n);
    K.cur += n;
}

void cursor(int d)
{
    int c = K.cur, n = (int) K.text.size();
    if (d < 0 && c > 0) { c--; while (c > 0 && ((unsigned char) K.text[c] & 0xC0) == 0x80) c--; }
    if (d > 0 && c < n) { c++; while (c < n && ((unsigned char) K.text[c] & 0xC0) == 0x80) c++; }
    K.cur = c;
}

void paste()
{
    const char *s = ImGui::GetClipboardText();
    if (!s) return;
    for (const unsigned char *p = (const unsigned char *) s; *p;)
    {
        unsigned ch = *p++;
        if (ch >= 0xC0)
        {
            int n = ch >= 0xF0 ? 3 : ch >= 0xE0 ? 2 : 1;
            ch &= 0x3F >> n;
            while (n-- && (*p & 0xC0) == 0x80) ch = ch << 6 | (*p++ & 63);
        }
        if (ch == '\r') continue;
        if (ch == '\n' || ch == '\t') ch = ' ';
        if (ch <= 0xFFFF) typeChar(ch);
    }
}

void backspace()
{
    const int e = K.cur;
    if (e <= 0) return;
    cursor(-1);
    K.text.erase((size_t) K.cur, (size_t) (e - K.cur));
}

void setMode(Mode m)
{
    if (K.mode != m)
    {
        K.mode = m;
        K.focusFirst = true;   /* the keys changed under the cursor */
    }
}

void press(const Key &k)
{
    if (!keyOk(k)) return;
    switch (k.code)
    {
        case K_SHIFT: K.shift = !K.shift; return;
        case K_SYM: setMode(M_SYMBOLS); K.shift = false; return;
        case K_ABC: setMode(M_LETTERS); return;
        case K_PAD: setMode(M_PAD); return;
        case K_BS: backspace(); return;
        case K_PASTE: paste(); return;
        case K_DONE: close(1); return;
    }
    unsigned ch = (unsigned) k.code;
    if (K.shift && ch >= 'a' && ch <= 'z')
    {
        ch = upper(ch);
        K.shift = false;
    }
    typeChar(ch);
}

/* one key: a round typewriter key for a character, a long one for the rest */
bool drawKey(ImDrawList *dl, const Key &k, ImVec2 a, ImVec2 b, bool focus)
{
    const bool ok = keyOk(k);
    const bool special = k.code < 32 && k.code != ' ';
    const bool lit = k.code == K_SHIFT && K.shift;
    const bool hov = ImGui::IsItemHovered();
    const ImU32 face = focus ? STAMP : lit ? GOLD : hov ? IM_COL32(236, 228, 200, 255) : IM_COL32(244, 240, 226, 255);
    const ImU32 rim = focus ? IM_COL32(120, 16, 16, 255) : INK;
    const ImU32 txt = !ok ? alpha(INK, 0.3f) : focus ? PAPER_LT : special ? INK_DIM : INK;
    const ImVec2 c((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f);
    if (k.label == nullptr)
    {
        const float r = ((b.x - a.x) < (b.y - a.y) ? (b.x - a.x) : (b.y - a.y)) * 0.5f;
        dl->AddCircleFilled(ImVec2(c.x + S(2), c.y + S(3)), r, IM_COL32(0, 0, 0, 70), 32);
        dl->AddCircleFilled(c, r, rim, 32);
        dl->AddCircleFilled(c, r - S(3), face, 32);
        if (focus) dl->AddCircle(c, r + S(4), alpha(STAMP, 0.5f), 32, S(2));
    }
    else
    {
        const float rr = (b.y - a.y) * 0.5f;
        dl->AddRectFilled(ImVec2(a.x + S(2), a.y + S(3)), ImVec2(b.x + S(2), b.y + S(3)), IM_COL32(0, 0, 0, 70), rr);
        dl->AddRectFilled(a, b, rim, rr);
        dl->AddRectFilled(ImVec2(a.x + S(3), a.y + S(3)), ImVec2(b.x - S(3), b.y - S(3)), k.code == K_DONE && !focus ? IM_COL32(230, 200, 190, 255) : face, rr - S(3));
        if (focus) dl->AddRect(ImVec2(a.x - S(4), a.y - S(4)), ImVec2(b.x + S(4), b.y + S(4)), alpha(STAMP, 0.5f), rr + S(4), 0, S(2));
    }
    const std::string t = keyText(k);
    const float fs = special || k.code == ' ' ? S(19) : S(28);
    ImFont *font = special || k.code == ' ' ? fontUi : fontType;
    const ImVec2 ts = font->CalcTextSizeA(fs, FLT_MAX, 0, t.c_str());
    dl->AddText(font, fs, ImVec2(c.x - ts.x * 0.5f, c.y - ts.y * 0.5f), txt, t.c_str());
    return ok;
}

} /* namespace */

bool oskOpen() { return K.open || K.wantOpen; }

static bool gOpenNext;   /* tests: the next field opens it */
void oskOpenNext() { gOpenNext = true; }

bool oskField(const char *label, char *buf, int cap, OskFilter filter)
{
    const ImGuiID id = ImGui::GetItemID();
    /* A on the focused field. ImGui's pad navigation starts text editing only on
     * Y (its "input" action); A merely activates, which an InputText ignores, so
     * IsItemActivated alone never saw the pad's A. Y still works too. */
    const bool padA = padFamily() != PadFamily::Keyboard && ImGui::IsItemFocused()
                      && ImGui::IsKeyPressed(ImGuiKey_GamepadFaceDown, false);
    if (!K.open && !K.wantOpen && (padA || (ImGui::IsItemActivated() && padFamily() != PadFamily::Keyboard) || gOpenNext))
    {
        gOpenNext = false;
        ImGui::ClearActiveID();   /* the keyboard types, not the field */
        K = State();
        K.wantOpen = true;
        K.id = id;
        K.label = label != nullptr && *label ? label : "TEXT";
        K.text = buf != nullptr ? buf : "";
        K.cap = cap > 1 ? cap : 2;
        K.filter = filter;
        if ((int) K.text.size() > K.cap - 1) K.text.resize((size_t) K.cap - 1);
        K.mode = filter == OSK_NUMBER || filter == OSK_HOSTPORT ? M_PAD : M_LETTERS;
        K.cur = (int) K.text.size();
        K.tOpen = ImGui::GetTime();
        K.focusFirst = true;
        return false;
    }
    if (K.id != id || K.open || K.wantOpen || K.result == 0)
    {
        return false;
    }
    const int r = K.result;
    K.result = 0;
    K.id = 0;
    if (buf != nullptr && cap > 0)
    {
        snprintf(buf, (size_t) cap, "%s", K.text.c_str());
    }
    return r == 1;
}

void oskDraw()
{
    if (K.wantOpen)
    {
        K.wantOpen = false;
        K.open = true;
        ImGui::OpenPopup(kPopup);
    }
    if (!K.open)
    {
        return;
    }
    ImGuiIO &io = ImGui::GetIO();
    const ImVec2 disp = io.DisplaySize;
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(disp);
    ImGui::PushStyleColor(ImGuiCol_ModalWindowDimBg, ImVec4(0.02f, 0.03f, 0.02f, 0.72f));
    const bool shown = ImGui::BeginPopupModal(kPopup, nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove
                                              | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground);
    ImGui::PopStyleColor();
    if (!shown)
    {
        K.open = false;   /* closed from elsewhere: keep the text, as B */
        if (K.result == 0) K.result = 2;
        return;
    }
    ImDrawList *dl = ImGui::GetWindowDrawList();
    const float t = (float) ((ImGui::GetTime() - K.tOpen) / 0.15 > 1.0 ? 1.0 : (ImGui::GetTime() - K.tOpen) / 0.15);

    /* the PC keyboard types in, as well */
    for (int i = 0; i < io.InputQueueCharacters.Size; i++)
    {
        const unsigned c = io.InputQueueCharacters[i];
        if (c == 22) paste(); else if (c >= 32) typeChar(c);
    }
    io.InputQueueCharacters.resize(0);
    if (ImGui::IsKeyPressed(ImGuiKey_Backspace)) backspace();
    if (ImGui::IsKeyPressed(ImGuiKey_Delete) && K.cur < (int) K.text.size()) { cursor(1); backspace(); }
    if (ImGui::IsKeyPressed(ImGuiKey_Home)) K.cur = 0;
    if (ImGui::IsKeyPressed(ImGuiKey_End)) K.cur = (int) K.text.size();
    if (ImGui::IsKeyPressed(ImGuiKey_V) && io.KeyCtrl) paste();

    /* the controller's own keys */
    if (ImGui::IsKeyPressed(ImGuiKey_GamepadFaceLeft)) backspace();
    if (ImGui::IsKeyPressed(ImGuiKey_GamepadFaceUp)) typeChar(' ');
    if (ImGui::IsKeyPressed(ImGuiKey_GamepadL1)) cursor(-1);
    if (ImGui::IsKeyPressed(ImGuiKey_GamepadR1)) cursor(1);
    if (ImGui::IsKeyPressed(ImGuiKey_GamepadL2, false) && K.mode != M_PAD) K.shift = !K.shift;
    if (ImGui::IsKeyPressed(ImGuiKey_GamepadR2, false))
    {
        if (K.mode == M_LETTERS && K.filter != OSK_HOSTPORT) setMode(M_SYMBOLS);
        else if (K.mode == M_SYMBOLS) setMode(M_LETTERS);
        else if (K.mode == M_PAD && K.filter == OSK_HOSTPORT) setMode(M_LETTERS);
        else if (K.filter == OSK_HOSTPORT) setMode(M_PAD);
    }
    if (ImGui::IsKeyPressed(ImGuiKey_GamepadStart, false) || ImGui::IsKeyPressed(ImGuiKey_Enter, false)
        || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false))
    {
        close(1);
    }
    else if (ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false) || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
    {
        close(2);
    }

    /* the top: the field's name, and what is typed, on a sheet */
    {
        const float pw = disp.x * 0.8f < S(1300) ? disp.x * 0.8f : S(1300), fs = S(44), ph = fs + S(110);
        const float x = (disp.x - pw) * 0.5f, y = disp.y * 0.22f - ph * 0.5f;
        dl->AddRectFilled(ImVec2(x + S(10), y + S(12)), ImVec2(x + pw + S(10), y + ph + S(12)), IM_COL32(0, 0, 0, 110));
        dl->AddRectFilled(ImVec2(x, y), ImVec2(x + pw, y + ph), PAPER_LT);
        dl->AddRect(ImVec2(x, y), ImVec2(x + pw, y + ph), PAPER_EDGE, 0, 0, S(2));
        dl->AddLine(ImVec2(x + S(24), y + S(44)), ImVec2(x + pw - S(24), y + S(44)), GOLD, S(2));
        const ImVec2 ls = fontUi->CalcTextSizeA(S(20), FLT_MAX, 0, K.label.c_str());
        dl->AddText(fontUi, S(20), ImVec2(x + (pw - ls.x) * 0.5f, y + S(14)), INK_DIM, K.label.c_str());
        const char *shownText = K.text.c_str();
        ImVec2 ts = fontType->CalcTextSizeA(fs, FLT_MAX, 0, shownText);
        float tx = x + (pw - ts.x) * 0.5f;
        const float ty = y + S(56), maxw = pw - S(80);
        if (ts.x > maxw) tx = x + S(40) + maxw - ts.x;
        dl->PushClipRect(ImVec2(x + S(30), y), ImVec2(x + pw - S(30), y + ph), true);
        if (K.text.empty())
        {
            const char *hint = K.mode == M_PAD ? "type a number" : "type here";
            const ImVec2 hs = fontType->CalcTextSizeA(fs * 0.7f, FLT_MAX, 0, hint);
            dl->AddText(fontType, fs * 0.7f, ImVec2(x + (pw - hs.x) * 0.5f, ty + (fs - hs.y) * 0.5f), alpha(INK_DIM, 0.6f), hint);
            tx = x + pw * 0.5f;
        }
        else
        {
            dl->AddText(fontType, fs, ImVec2(tx, ty), INK, shownText);
        }
        {
            const float cx = K.text.empty() ? 0 : fontType->CalcTextSizeA(fs, FLT_MAX, 0, shownText, shownText + (K.cur < (int) K.text.size() ? K.cur : (int) K.text.size())).x;
            if (fmod(ImGui::GetTime(), 1.0) < 0.6) dl->AddRectFilled(ImVec2(tx + cx + S(1), ty + S(4)), ImVec2(tx + cx + S(5), ty + fs - S(2)), STAMP);
        }
        dl->PopClipRect();
        char cnt[32];
        snprintf(cnt, sizeof cnt, "%d / %d", (int) K.text.size(), K.cap - 1);
        const ImVec2 cs = fontUi->CalcTextSizeA(S(16), FLT_MAX, 0, cnt);
        dl->AddText(fontUi, S(16), ImVec2(x + pw - cs.x - S(20), y + ph - cs.y - S(10)), INK_DIM, cnt);
    }

    /* the bottom: the keys, then the buttons that do the rest */
    if (K.open)
    {
        const Layout L = layout();
        float units = 0;
        for (auto &r : L) units = rowWidth(r) > units ? rowWidth(r) : units;
        const float kh = S(70) < (disp.y * 0.42f - S(90)) / (float) L.size() ? S(70) : (disp.y * 0.42f - S(90)) / (float) L.size();
        const float gap = S(10);
        float ku = (disp.x * 0.86f < S(1300) ? disp.x * 0.86f : S(1300)) - S(60);
        ku = ku / units < kh * 1.2f ? ku / units : kh * 1.2f;
        if (K.mode == M_PAD) ku = kh * 1.6f;
        const float kw = ku * units + gap * 2;
        const float pw = kw + S(60) > S(900) ? kw + S(60) : S(900);
        const float ph = (float) L.size() * (kh + gap) + S(100);
        const float x0 = (disp.x - pw) * 0.5f, y0 = disp.y - ph - S(24) + (1 - t) * S(30);
        dl->AddRectFilled(ImVec2(x0 + S(10), y0 + S(12)), ImVec2(x0 + pw + S(10), y0 + ph + S(12)), IM_COL32(0, 0, 0, 110));
        dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x0 + pw, y0 + ph), PAPER);
        dl->AddRect(ImVec2(x0, y0), ImVec2(x0 + pw, y0 + ph), PAPER_EDGE, 0, 0, S(2));
        ImGui::PushID((int) K.mode);
        for (int r = 0; r < (int) L.size() && K.open; r++)
        {
            float x = x0 + (pw - rowWidth(L[r]) * ku) * 0.5f;
            const float y = y0 + S(28) + (float) r * (kh + gap);
            for (int c = 0; c < (int) L[r].size(); c++)
            {
                const Key &k = L[r][c];
                const ImVec2 a(x + gap * 0.5f, y), b(x + k.w * ku - gap * 0.5f, y + kh);
                ImGui::SetCursorScreenPos(a);
                ImGui::PushID(r * 64 + c);
                const bool hit = ImGui::InvisibleButton("k", ImVec2(b.x - a.x, b.y - a.y), ImGuiButtonFlags_EnableNav);
                const bool first = (K.mode == M_PAD) ? (r == 0 && c == 0) : (r == 1 && c == 0);
                if (first && K.focusFirst)
                {
                    ImGui::SetKeyboardFocusHere(-1);
                    ImGui::GetCurrentContext()->NavCursorVisible = true;   /* the picked key shows at once */
                    K.focusFirst = false;
                }
                const bool focus = ImGui::IsItemFocused() && ImGui::GetCurrentContext()->NavCursorVisible;
                drawKey(dl, k, a, b, focus);
                ImGui::PopID();
                if (hit)
                {
                    press(k);
                    if (!K.open) break;
                }
                x += k.w * ku;
            }
        }
        ImGui::PopID();

        /* what the other buttons do, in the device's glyphs */
        const float gh = S(30);
        float px = x0 + S(30);
        const float py = y0 + ph - S(50);
        struct { ImGuiKey k; const char *t; } p[] = {
            { ImGuiKey_GamepadFaceDown, "TYPE" }, { ImGuiKey_GamepadFaceLeft, "DELETE" }, { ImGuiKey_GamepadFaceUp, "SPACE" },
            { ImGuiKey_GamepadL2, "SHIFT" }, { ImGuiKey_GamepadR2, "SYMBOLS" }, { ImGuiKey_GamepadStart, "DONE" },
            { ImGuiKey_GamepadFaceRight, "BACK" },
        };
        if (padFamily() != PadFamily::Keyboard)
        {   /* centred under the keys; smaller when the panel is narrow */
            float total = 0, h = gh;
            for (auto &e : p) total += prompt(ImGui::GetForegroundDrawList(), ImVec2(-10000, -10000), e.k, e.t, h) + S(24);
            if (total - S(24) > pw - S(40)) h = gh * (pw - S(40)) / (total - S(24));
            total = 0;
            for (auto &e : p) total += prompt(ImGui::GetForegroundDrawList(), ImVec2(-10000, -10000), e.k, e.t, h) + S(24);
            px = x0 + (pw - (total - S(24))) * 0.5f;
            for (auto &e : p) px += prompt(dl, ImVec2(px, py + (gh - h) * 0.5f), e.k, e.t, h) + S(24);
        }
        else
        {
            dl->AddText(fontUi, S(19), ImVec2(px, py + S(4)), INK_DIM, "TYPE ON THE KEYBOARD  -  ENTER: DONE  -  ESC: BACK");
        }
    }
    ImGui::EndPopup();
}

} /* namespace ov */
