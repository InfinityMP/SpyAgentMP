/**
 * ov_chat.cpp - the in-game chat in the bottom-left corner (ov_chat.h).
 */
#include <SDL.h>
#include <float.h>
#include <stdio.h>
#include <string.h>
#include <string>
#include <vector>
#include "imgui.h"
#include "ov_chat.h"
#include "ov_kit.h"
#include "ov_osk.h"
#include "ov_pads.h"
#include "overlay_theme.h"

namespace ov {

namespace {

constexpr int kLines = 8;            /* kept, newest last */
constexpr double kShow = 3.0;        /* each line, before it fades */
constexpr double kFade = 3.0;

struct Line
{
    std::string who, text;
    int slot = -1;                   /* the member's, for its colour; -1 = unknown */
    double born = 0.0;               /* ImGui time */
};

std::vector<Line> gLines;            /* render thread */
int gSeen = -1;                      /* chatTotal taken in; -1 = not yet (the history is old news) */
SDL_atomic_t gTyping;                /* the line is open */
SDL_atomic_t gFocus;                 /* give it the keyboard on the next frame */
char gBuf[96];                       /* render thread */

/* the players' colours, as Rare's multiplayer gives them on the radar */
ImU32 slotColour(int slot)
{
    static const ImU32 cols[4] = { IM_COL32(235, 70, 60, 255), IM_COL32(80, 140, 255, 255),
                                   IM_COL32(245, 205, 50, 255), IM_COL32(80, 210, 95, 255) };
    return slot >= 0 && slot < 4 ? cols[slot] : IM_COL32(230, 225, 205, 255);
}

ImU32 withAlpha(ImU32 c, float a)
{
    const int base = (int) ((c >> IM_COL32_A_SHIFT) & 0xFF);
    return (c & ~IM_COL32_A_MASK) | ((ImU32) (base * (a < 0 ? 0 : a > 1 ? 1 : a)) << IM_COL32_A_SHIFT);
}

/* new lines since the last frame, from the room's history ("name: text", newest first) */
void takeIn(const OvSnapshot &s, double now)
{
    if (gSeen < 0 || s.chatTotal < gSeen)
    {
        gSeen = s.chatTotal;   /* first look, or a new room: the history is not news */
        return;
    }
    int fresh = s.chatTotal - gSeen;
    gSeen = s.chatTotal;
    if (fresh > s.chatCount) fresh = s.chatCount;
    for (int i = fresh - 1; i >= 0; i--)
    {
        Line l;
        const char *line = s.chat[i];
        const char *colon = strstr(line, ": ");
        l.who = colon != nullptr ? std::string(line, (size_t) (colon - line)) : std::string();
        l.text = colon != nullptr ? std::string(colon + 2) : std::string(line);
        for (int m = 0; m < 4; m++)
        {
            if (s.members[m].used && l.who == s.members[m].name) l.slot = m;
        }
        l.born = now;
        gLines.push_back(l);
        if ((int) gLines.size() > kLines) gLines.erase(gLines.begin());
    }
}

void close()
{
    SDL_AtomicSet(&gTyping, 0);
    gBuf[0] = '\0';
}

} /* namespace */

void chatOpen()
{
    if (SDL_AtomicGet(&gTyping))
    {
        return;
    }
    SDL_AtomicSet(&gFocus, 1);
    SDL_AtomicSet(&gTyping, 1);
}

bool chatTyping()
{
    return SDL_AtomicGet(&gTyping) != 0;
}

bool chatVisible(const OvSnapshot &s)
{
    if (chatTyping() || (gSeen >= 0 && s.chatTotal != gSeen) || gSeen < 0)
    {
        return true;
    }
    const double now = ImGui::GetCurrentContext() != nullptr ? ImGui::GetTime() : 0.0;
    for (const Line &l : gLines)
    {
        if (now - l.born < kShow + kFade) return true;
    }
    return false;
}

void chatDraw(const OvSnapshot &s, bool overlayOpen)
{
    const double now = ImGui::GetTime();
    takeIn(s, now);
    {   /* tests: GE_CHAT_TEST="line" says it 3 s into a room; GE_CHAT_OPEN=1 then opens the line */
        static double inRoom = -1.0;
        static bool said;
        const char *say = SDL_getenv("GE_CHAT_TEST");
        if (say != nullptr && !said && s.inLobby)
        {
            if (inRoom < 0.0) inRoom = now;
            if (now - inRoom > 3.0 + (s.isHost ? 0.0 : 1.5))
            {
                OvCmd c = {};
                c.type = OV_CMD_SAY;
                snprintf(c.text, sizeof(c.text), "%s", say);
                ovBridgePush(&c);
                said = true;
                if (SDL_getenv("GE_CHAT_OPEN") != nullptr) chatOpen();
            }
        }
    }
    if (!s.inLobby && chatTyping())
    {
        close();   /* left the room */
    }
    if (overlayOpen)
    {
        if (chatTyping()) close();   /* the overlay's own chat is up */
        return;
    }

    const bool typing = chatTyping();
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    const ImVec2 disp = ImGui::GetIO().DisplaySize;
    const float fs = S(22), x = S(28), width = S(640);
    const float baseY = disp.y - S(150);

    if (typing)
    {
        ImGui::SetNextWindowPos(ImVec2(x - S(8), baseY - S(4)));
        ImGui::SetNextWindowSize(ImVec2(width + S(16), S(46)));
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.03f, 0.03f, 0.02f, 0.72f));
        ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.92f, 0.90f, 0.82f, 1.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
        ImGui::Begin("##hudchat", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove
                     | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing);
        ImGui::PushFont(fontType, fs);
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(GOLD), "SAY:");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(-1.0f);
        if (SDL_AtomicSet(&gFocus, 0))
        {
            ImGui::SetWindowFocus();
            ImGui::SetKeyboardFocusHere();
        }
        const bool enter = ImGui::InputText("##say", gBuf, sizeof(gBuf), ImGuiInputTextFlags_EnterReturnsTrue);
        const bool oskDone = oskField("SAY", gBuf, (int) sizeof(gBuf));
        ImGui::PopFont();
        ImGui::End();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(3);
        if (enter || oskDone)
        {
            if (gBuf[0] != '\0')
            {
                OvCmd c = {};
                c.type = OV_CMD_SAY;
                snprintf(c.text, sizeof(c.text), "%s", gBuf);
                ovBridgePush(&c);
            }
            close();
        }
        else if (!oskOpen() && (ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false)))
        {
            close();
        }
    }

    /* the lines, newest at the bottom, over the "SAY:" line */
    float y = baseY - S(8);
    for (int i = (int) gLines.size() - 1; i >= 0; i--)
    {
        const Line &l = gLines[(size_t) i];
        const double age = now - l.born;
        if (!typing && age > kShow + kFade) continue;
        const float a = typing || age < kShow ? 1.0f : (float) (1.0 - (age - kShow) / kFade);
        const std::string who = l.who.empty() ? std::string() : l.who + ":";
        const ImVec2 ws = who.empty() ? ImVec2(0, 0) : fontType->CalcTextSizeA(fs, FLT_MAX, 0, who.c_str());
        const float gap = who.empty() ? 0.0f : S(10);
        const ImVec2 ts = fontType->CalcTextSizeA(fs, FLT_MAX, width - ws.x - gap, l.text.c_str());
        y -= ts.y + S(8);
        dl->AddRectFilled(ImVec2(x - S(8), y - S(3)), ImVec2(x + ws.x + gap + ts.x + S(8), y + ts.y + S(3)),
                          IM_COL32(8, 8, 6, (int) (150 * a)), S(3));
        const ImVec2 shadow(S(1.5f), S(1.5f));
        if (!who.empty())
        {
            dl->AddText(fontType, fs, ImVec2(x + shadow.x, y + shadow.y), IM_COL32(0, 0, 0, (int) (200 * a)), who.c_str());
            dl->AddText(fontType, fs, ImVec2(x, y), withAlpha(slotColour(l.slot), a), who.c_str());
        }
        const ImVec2 tp(x + ws.x + gap, y);
        dl->AddText(fontType, fs, ImVec2(tp.x + shadow.x, tp.y + shadow.y), IM_COL32(0, 0, 0, (int) (200 * a)), l.text.c_str(), nullptr, width - ws.x - gap);
        dl->AddText(fontType, fs, tp, IM_COL32(236, 232, 214, (int) (255 * a)), l.text.c_str(), nullptr, width - ws.x - gap);
    }

    if (typing)
    {   /* how to leave, under the line, in the device's glyphs */
        const float gh = S(24);
        float px = x;
        const float py = baseY + S(48);
        const ImU32 lt = IM_COL32(236, 232, 214, 255), dk = IM_COL32(20, 18, 12, 255);
        px += prompt(dl, ImVec2(px, py), ImGuiKey_GamepadFaceDown, "SEND", gh, lt, dk, lt) + S(18);
        prompt(dl, ImVec2(px, py), ImGuiKey_GamepadFaceRight, "CANCEL", gh, lt, dk, lt);
    }
}

} /* namespace ov */
