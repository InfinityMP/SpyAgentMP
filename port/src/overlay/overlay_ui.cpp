/**
 * overlay_ui.cpp - the overlay's pages, drawn as an MI6 dossier (render
 * thread; reads the bridge's snapshot, sends commands through it).
 *
 *   ONLINE   the agent card (name, network), then one of:
 *            FIND   the room list (LAN + online), join by address
 *            HOST   open a room, listed online or not
 *            CONNECTING / the lobby: roster, READY / START, comms (chat)
 */
#include <float.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "imgui.h"
#include "port_net.h"
#include "port_overlay.h"
#include "ov_bridge.h"
#include "overlay_theme.h"

using namespace ov;

namespace {

int gPage = PORT_OVERLAY_PAGE_FIND;
char gName[24];
char gRoomName[32];
char gAddress[64];
char gChat[OV_TEXT_MAX];
bool gWantRefresh = true;
double gLastRefresh = -100.0;
int gSeenListVersion = -1;
bool gAsked;                 /* we sent HOST / JOIN and are waiting */
bool gFocusChat;

void send(int type, int arg = 0, const char *text = nullptr)
{
    OvCmd c = {};
    c.type = type;
    c.arg = arg;
    if (text != nullptr)
    {
        snprintf(c.text, sizeof(c.text), "%s", text);
    }
    ovBridgePush(&c);
}

/* ---- drawing helpers -------------------------------------------------------------------- */

void rotatedRect(ImDrawList *dl, ImVec2 c, ImVec2 half, float rad, ImU32 col, float thick)
{
    const float cs = cosf(rad), sn = sinf(rad);
    ImVec2 p[4] = { ImVec2(-half.x, -half.y), ImVec2(half.x, -half.y), ImVec2(half.x, half.y), ImVec2(-half.x, half.y) };
    for (ImVec2 &q : p)
    {
        q = ImVec2(c.x + q.x * cs - q.y * sn, c.y + q.x * sn + q.y * cs);
    }
    dl->AddQuad(p[0], p[1], p[2], p[3], col, thick);
}

void label(const char *text)
{
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(INK_DIM));
    ImGui::PushFont(fontUi, S(17));
    ImGui::TextUnformatted(text);
    ImGui::PopFont();
    ImGui::PopStyleColor();
}

void heading(const char *text)
{
    ImGui::PushFont(fontUi, S(30));
    ImGui::TextUnformatted(text);
    ImGui::PopFont();
    const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
    ImGui::GetWindowDrawList()->AddLine(ImVec2(a.x, b.y + S(2)), ImVec2(a.x + S(64), b.y + S(2)), GOLD, S(3));
    ImGui::Dummy(ImVec2(0, S(6)));
}

void typed(const char *fmt, ...) IM_FMTARGS(1);
void typed(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    ImGui::PushFont(fontType, 0.0f);
    ImGui::TextV(fmt, ap);
    ImGui::PopFont();
    va_end(ap);
}

/* the red rubber-stamp button: the page's main action */
bool stampButton(const char *text, bool enabled = true, ImVec2 size = ImVec2(0, 0))
{
    ImGui::BeginDisabled(!enabled);
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(STAMP));
    ImGui::PushStyleColor(ImGuiCol_Border, ImGui::ColorConvertU32ToFloat4(STAMP));
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.69f, 0.12f, 0.12f, 0.06f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.69f, 0.12f, 0.12f, 0.16f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.69f, 0.12f, 0.12f, 0.28f));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, S(3));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(S(22), S(10)));
    ImGui::PushFont(fontUi, S(26));
    const bool hit = ImGui::Button(text, size);
    ImGui::PopFont();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(5);
    ImGui::EndDisabled();
    return hit && enabled;
}

bool plainButton(const char *text, bool enabled = true)
{
    ImGui::BeginDisabled(!enabled);
    const bool hit = ImGui::Button(text);
    ImGui::EndDisabled();
    return hit && enabled;
}

/* a manila tab on the folder's top edge */
bool folderTab(ImDrawList *dl, ImVec2 pos, float w, float h, const char *text, bool active)
{
    const ImVec2 b(pos.x + w, pos.y + h);
    const float slant = h * 0.45f;
    dl->AddQuadFilled(ImVec2(pos.x, b.y), ImVec2(pos.x + slant, pos.y), ImVec2(b.x - slant, pos.y), b,
                      active ? PAPER : PAPER_DK);
    dl->AddLine(ImVec2(pos.x, b.y), ImVec2(pos.x + slant, pos.y), PAPER_EDGE, S(2));
    dl->AddLine(ImVec2(pos.x + slant, pos.y), ImVec2(b.x - slant, pos.y), PAPER_EDGE, S(2));
    dl->AddLine(ImVec2(b.x - slant, pos.y), b, PAPER_EDGE, S(2));
    const ImVec2 ts = fontUi->CalcTextSizeA(S(22), FLT_MAX, 0, text);
    dl->AddText(fontUi, S(22), ImVec2(pos.x + (w - ts.x) * 0.5f, pos.y + (h - ts.y) * 0.55f), active ? INK : INK_DIM, text);
    ImGui::SetCursorScreenPos(pos);
    ImGui::PushID(text);
    const bool hit = ImGui::InvisibleButton("tab", ImVec2(w, h));
    ImGui::PopID();
    return hit;
}

/* the agent's ID photo: GE's are of the actors, so a silhouette stands in */
void mugshot(ImDrawList *dl, ImVec2 p, ImVec2 size)
{
    const ImVec2 b(p.x + size.x, p.y + size.y);
    dl->AddRectFilled(ImVec2(p.x - S(6), p.y - S(6)), ImVec2(b.x + S(6), b.y + S(6)), IM_COL32(244, 242, 234, 255));
    dl->AddRectFilledMultiColor(p, b, IM_COL32(150, 150, 146, 255), IM_COL32(150, 150, 146, 255),
                                IM_COL32(96, 96, 92, 255), IM_COL32(96, 96, 92, 255));
    const ImU32 sil = IM_COL32(34, 34, 34, 255);
    const ImVec2 head(p.x + size.x * 0.5f, p.y + size.y * 0.38f);
    dl->AddCircleFilled(head, size.x * 0.20f, sil, 32);
    dl->AddRectFilled(ImVec2(head.x - size.x * 0.08f, head.y + size.x * 0.12f), ImVec2(head.x + size.x * 0.08f, head.y + size.x * 0.30f), sil);
    dl->PathArcTo(ImVec2(head.x, b.y + size.y * 0.02f), size.x * 0.44f, 3.14159265f, 6.2831853f, 32);
    dl->PathFillConvex(sil);
    /* a white tie knot and collar, as the dossier photos all wear a tux */
    dl->AddTriangleFilled(ImVec2(head.x - size.x * 0.10f, b.y - size.y * 0.30f), ImVec2(head.x + size.x * 0.10f, b.y - size.y * 0.30f),
                          ImVec2(head.x, b.y - size.y * 0.12f), IM_COL32(236, 236, 230, 255));
    dl->AddTriangleFilled(ImVec2(head.x - size.x * 0.07f, b.y - size.y * 0.28f), ImVec2(head.x + size.x * 0.07f, b.y - size.y * 0.28f),
                          ImVec2(head.x, b.y - size.y * 0.22f), sil);
}

const char *linkText(const OvMember &m, char *buf, size_t cap)
{
    if (m.isYou)
    {
        return "YOU";
    }
    const char *kind = m.link == PORTNET_LINK_DIRECT ? "DIRECT" : m.link == PORTNET_LINK_RELAY ? "RELAY" : "CONNECTING";
    if (m.rtt > 0)
    {
        snprintf(buf, cap, "%s  %d MS", kind, m.rtt);
        return buf;
    }
    return kind;
}

/* ---- pages -------------------------------------------------------------------------------- */

void agentCard(const OvSnapshot &s, float width)
{
    ImDrawList *dl = ImGui::GetWindowDrawList();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const ImVec2 photo(width * 0.78f, width * 0.92f);
    mugshot(dl, ImVec2(p.x + S(6), p.y + S(6)), photo);
    ImGui::Dummy(ImVec2(width, photo.y + S(22)));

    label("AGENT");
    if (!ImGui::IsAnyItemActive() || gName[0] == '\0')
    {
        static char last[24];
        if (strcmp(last, s.name) != 0)
        {
            snprintf(gName, sizeof(gName), "%s", s.name);
            snprintf(last, sizeof(last), "%s", s.name);
        }
    }
    ImGui::PushFont(fontType, S(24));
    ImGui::SetNextItemWidth(width);
    ImGui::BeginDisabled(s.inLobby);
    ImGui::InputText("##agent", gName, sizeof(gName), ImGuiInputTextFlags_CharsNoBlank | ImGuiInputTextFlags_AutoSelectAll);
    if (ImGui::IsItemDeactivatedAfterEdit() && gName[0] != '\0')
    {
        send(OV_CMD_NAME, 0, gName);
    }
    ImGui::EndDisabled();
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(0, S(8)));

    label("ONLINE ROOMS");
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(s.beholder ? GO : INK_DIM));
    typed("%s", s.beholder ? "BEHOLDER LINK UP" : "LAN / ADDRESS ONLY");
    ImGui::PopStyleColor();
    ImGui::Dummy(ImVec2(0, S(4)));
    label("CLEARANCE");
    typed("%s", s.inLobby ? (s.isHost ? "HOST" : "FIELD AGENT") : "STANDBY");
}

void findPage(const OvSnapshot &s, float width, float height)
{
    const double now = ImGui::GetTime();
    if (!s.searching && (gWantRefresh || now - gLastRefresh > 20.0))
    {
        gWantRefresh = false;
        gLastRefresh = now;
        send(OV_CMD_LIST);
    }

    const ImVec2 top = ImGui::GetCursorPos();
    heading("AVAILABLE OPERATIONS");
    const ImVec2 below = ImGui::GetCursorPos();
    ImGui::SetCursorPos(ImVec2(top.x + width - S(150), top.y + S(2)));
    if (plainButton(s.searching ? "SEARCHING" : "REFRESH", !s.searching))
    {
        gWantRefresh = true;
    }
    ImGui::SetCursorPos(below);

    const float tableH = height - S(210);
    const ImGuiTableFlags tf = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_BordersOuterH
                             | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp;
    bool joined = false;
    if (ImGui::BeginTable("rooms", 4, tf, ImVec2(width, tableH)))
    {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("OPERATION", ImGuiTableColumnFlags_WidthStretch, 3.0f);
        ImGui::TableSetupColumn("AGENTS", ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupColumn("NETWORK", ImGuiTableColumnFlags_WidthStretch, 1.2f);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, S(110));
        ImGui::PushFont(fontUi, S(17));
        ImGui::TableHeadersRow();
        ImGui::PopFont();
        for (int i = 0; i < s.roomCount && !joined; i++)
        {
            const OvRoom &r = s.rooms[i];
            const bool full = r.players >= r.max;
            ImGui::TableNextRow(0, S(42));
            ImGui::PushID(i);
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            ImGui::PushFont(fontType, 0.0f);
            if (ImGui::Selectable(r.name, false, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap
                                                 | ImGuiSelectableFlags_AllowDoubleClick)
                && ImGui::IsMouseDoubleClicked(0) && !full)
            {
                send(OV_CMD_JOIN, 0, r.id);
                joined = true;
            }
            ImGui::PopFont();
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            typed("%d / %d", r.players, r.max);
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(r.online ? GOLD : INK_DIM));
            ImGui::TextUnformatted(r.online ? "ONLINE" : "LAN");
            ImGui::PopStyleColor();
            ImGui::TableNextColumn();
            if (plainButton(full ? "FULL" : "JOIN", !full))
            {
                send(OV_CMD_JOIN, 0, r.id);
                joined = true;
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (joined)
    {
        gAsked = true;
    }
    if (s.roomCount == 0)
    {
        const ImVec2 p = ImGui::GetItemRectMin();
        ImGui::GetWindowDrawList()->AddText(fontType, S(20), ImVec2(p.x + S(14), p.y + S(56)), INK_DIM,
                                            s.searching ? "SEARCHING THE AIRWAVES..." : "NO OPERATIONS UNDER WAY. OPEN ONE ON THE HOST TAB.");
    }

    ImGui::Dummy(ImVec2(0, S(8)));
    label("DIRECT LINE  -  THE HOST'S ADDRESS (IP OR IP:PORT)");
    ImGui::PushFont(fontType, 0.0f);
    ImGui::SetNextItemWidth(width - S(130));
    const bool enter = ImGui::InputTextWithHint("##addr", "192.168.1.20", gAddress, sizeof(gAddress),
                                                ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CharsNoBlank);
    ImGui::PopFont();
    ImGui::SameLine();
    if ((plainButton("CONNECT", gAddress[0] != '\0') || (enter && gAddress[0] != '\0')))
    {
        send(OV_CMD_JOIN, 0, gAddress);
        gAsked = true;
    }
}

void hostPage(const OvSnapshot &s, float width)
{
    heading("OPEN AN OPERATION");
    if (gRoomName[0] == '\0' && s.name[0] != '\0')
    {
        snprintf(gRoomName, sizeof(gRoomName), "%s's game", s.name);
    }
    label("OPERATION NAME");
    ImGui::PushFont(fontType, S(24));
    ImGui::SetNextItemWidth(width * 0.7f);
    ImGui::InputText("##room", gRoomName, sizeof(gRoomName));
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(0, S(10)));

    bool publish = s.publish != 0;
    ImGui::BeginDisabled(!s.beholder);
    if (ImGui::Checkbox("LIST IT ON THE ONLINE ROOM BOARD", &publish))
    {
        send(OV_CMD_PUBLISH, publish ? 1 : 0);
    }
    ImGui::EndDisabled();
    ImGui::PushTextWrapPos(width);
    typed("%s", s.beholder
        ? "Anyone with this build can find and join it, no addresses or port forwarding. Players on your network and anyone with your address can join either way."
        : "beholder.dll is missing, so the room is LAN only. Players on your network see it; others need your address.");
    ImGui::PopTextWrapPos();
    ImGui::Dummy(ImVec2(0, S(18)));

    if (s.soloMission)
    {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(STAMP));
        typed("ABORT OR FINISH THE MISSION FIRST.");
        ImGui::PopStyleColor();
    }
    if (stampButton("OPEN OPERATION", !s.soloMission && gRoomName[0] != '\0'))
    {
        send(OV_CMD_HOST, 0, gRoomName);
        gAsked = true;
    }
    ImGui::Dummy(ImVec2(0, S(10)));
    ImGui::PushTextWrapPos(width);
    label("The arena, scenario and weapons are chosen in the game's multiplayer setup, which opens behind this dossier.");
    ImGui::PopTextWrapPos();
}

void connectingPage(const OvSnapshot &s)
{
    heading("ESTABLISHING CONTACT");
    const int dots = (int) (ImGui::GetTime() * 2.0) % 4;
    typed("STAND BY%.*s", dots, "...");
    ImGui::Dummy(ImVec2(0, S(6)));
    if (s.status[0] != '\0')
    {
        typed("> %s", s.status);
    }
    ImGui::Dummy(ImVec2(0, S(16)));
    if (plainButton("ABORT"))
    {
        send(OV_CMD_LEAVE);
        gAsked = false;
    }
}

void lobbyPage(const OvSnapshot &s, float width, float height)
{
    char title[64];
    snprintf(title, sizeof(title), "OPERATION: %s", s.lobbyName);
    heading(title);
    label(s.isHost ? "YOU ARE THE HOST" : "HOSTED BY ANOTHER AGENT");

    const ImGuiTableFlags tf = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_BordersOuterH
                             | ImGuiTableFlags_SizingStretchProp;
    if (ImGui::BeginTable("roster", 4, tf, ImVec2(width, 0)))
    {
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, S(50));
        ImGui::TableSetupColumn("AGENT", ImGuiTableColumnFlags_WidthStretch, 2.5f);
        ImGui::TableSetupColumn("STATUS", ImGuiTableColumnFlags_WidthStretch, 1.2f);
        ImGui::TableSetupColumn("LINE", ImGuiTableColumnFlags_WidthStretch, 1.6f);
        ImGui::PushFont(fontUi, S(17));
        ImGui::TableHeadersRow();
        ImGui::PopFont();
        for (int i = 0; i < 4; i++)
        {
            const OvMember &m = s.members[i];
            char buf[32];
            ImGui::TableNextRow(0, S(38));
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            ImGui::Text("P%d", i + 1);
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            if (!m.used)
            {
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(INK_DIM));
                typed("- VACANT -");
                ImGui::PopStyleColor();
                continue;
            }
            typed("%s%s", m.name, m.isYou ? "  (YOU)" : "");
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(m.isHost ? GOLD : m.ready ? GO : INK_DIM));
            ImGui::TextUnformatted(m.isHost ? "HOST" : m.ready ? "READY" : "NOT READY");
            ImGui::PopStyleColor();
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(linkText(m, buf, sizeof(buf)));
        }
        ImGui::EndTable();
    }
    ImGui::Dummy(ImVec2(0, S(8)));

    if (s.isHost)
    {
        const bool canStart = s.allReady && s.memberCount >= 2 && !s.matchActive;
        if (stampButton("START MISSION", canStart))
        {
            send(OV_CMD_START);
        }
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        label(s.matchActive ? "MISSION UNDER WAY" : s.memberCount < 2 ? "WAITING FOR AGENTS" : s.allReady ? "ALL AGENTS READY" : "WAITING FOR EVERY AGENT TO BE READY");
    }
    else
    {
        if (stampButton(s.ready ? "STAND DOWN" : "READY", !s.matchActive))
        {
            send(OV_CMD_READY, s.ready ? 0 : 1);
        }
    }
    ImGui::SameLine(width - S(170));
    if (plainButton(s.isHost ? "CLOSE ROOM" : "LEAVE"))
    {
        send(OV_CMD_LEAVE);
        gAsked = false;
    }
    ImGui::Dummy(ImVec2(0, S(6)));

    label("COMMS");
    const float chatH = height - (ImGui::GetCursorScreenPos().y - ImGui::GetWindowPos().y) - S(10);
    ImGui::BeginChild("comms", ImVec2(width, chatH > S(120) ? chatH - S(50) : S(70)), ImGuiChildFlags_Borders);
    ImGui::PushFont(fontType, S(19));
    for (int i = s.chatCount - 1; i >= 0; i--)
    {
        ImGui::TextWrapped("%s", s.chat[i]);
    }
    ImGui::PopFont();
    {
        static int lastCount = -1;
        if (s.chatCount != lastCount)
        {
            lastCount = s.chatCount;
            ImGui::SetScrollHereY(1.0f);
        }
    }
    ImGui::EndChild();
    ImGui::PushFont(fontType, 0.0f);
    ImGui::SetNextItemWidth(width - S(110));
    if (gFocusChat)
    {
        ImGui::SetKeyboardFocusHere();
        gFocusChat = false;
    }
    const bool enter = ImGui::InputTextWithHint("##say", "type a message", gChat, sizeof(gChat), ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::PopFont();
    ImGui::SameLine();
    if ((plainButton("SEND", gChat[0] != '\0') || enter) && gChat[0] != '\0')
    {
        send(OV_CMD_SAY, 0, gChat);
        gChat[0] = '\0';
        gFocusChat = true;
    }
}

} /* namespace */

extern "C" void ovUiOpened(int tab, int page)
{
    (void) tab;   /* one tab so far */
    if (page >= 0)
    {
        gPage = page;
    }
    gWantRefresh = true;
}

extern "C" void ovUiRun(const OvSnapshot *snap, int *keepOpen)
{
    const OvSnapshot &s = *snap;
    const ImGuiIO &io = ImGui::GetIO();
    const ImVec2 disp = io.DisplaySize;

    if (gAsked && (s.inLobby || s.netState != PORTNET_CONNECTING))
    {
        gAsked = s.netState == PORTNET_CONNECTING;
    }

    ImGui::GetBackgroundDrawList()->AddRectFilled(ImVec2(0, 0), disp, SHADE);

    const ImVec2 size(S(1280), S(800));
    const ImVec2 pos((disp.x - size.x) * 0.5f, (disp.y - size.y) * 0.5f);
    ImGui::SetNextWindowPos(pos);
    ImGui::SetNextWindowSize(size);
    ImGui::Begin("##dossier", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings
                 | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoNav);
    ImDrawList *dl = ImGui::GetWindowDrawList();

    /* the folder: tabs on top, the cover, the sheet clipped inside */
    const float tabH = S(48);
    const ImVec2 body(pos.x, pos.y + tabH);
    const ImVec2 end(pos.x + size.x, pos.y + size.y);
    dl->AddRectFilled(ImVec2(body.x + S(12), body.y + S(14)), ImVec2(end.x + S(12), end.y + S(14)), IM_COL32(0, 0, 0, 110));
    folderTab(dl, ImVec2(pos.x + S(40), pos.y), S(220), tabH + S(2), "ONLINE", true);
    dl->AddRectFilled(body, end, PAPER);
    dl->AddRect(body, end, PAPER_EDGE, 0, 0, S(2));
    {
        const char *brand = "GOLDENEYE  MP";
        const ImVec2 ts = fontUi->CalcTextSizeA(S(28), FLT_MAX, 0, brand);
        dl->AddText(fontUi, S(28), ImVec2(end.x - ts.x - S(24), pos.y + (tabH - ts.y) * 0.5f), GOLD, brand);
    }
    const ImVec2 sheet(body.x + S(26), body.y + S(22));
    const ImVec2 sheetEnd(end.x - S(26), end.y - S(56));
    dl->AddRectFilled(sheet, sheetEnd, PAPER_LT);
    dl->AddRect(sheet, sheetEnd, IM_COL32(170, 156, 112, 255), 0, 0, S(1));
    paperClip(dl, ImVec2(sheet.x + S(40), sheet.y - S(18)), S(70));

    /* letterhead */
    dl->AddText(fontType, S(20), ImVec2(sheet.x + S(110), sheet.y + S(18)), INK_DIM,
                "SECRET INTELLIGENCE SERVICE  //  NETWORK OPERATIONS  //  FILE 007-MP");
    dl->AddLine(ImVec2(sheet.x + S(24), sheet.y + S(52)), ImVec2(sheetEnd.x - S(24), sheet.y + S(52)), GOLD, S(2));
    {
        const ImVec2 c(sheetEnd.x - S(170), sheet.y + S(36));
        const ImU32 col = IM_COL32(176, 30, 30, 130);
        stampText(dl, fontUi, S(26), c, col, -0.10f, "FOR YOUR EYES ONLY");
        rotatedRect(dl, c, ImVec2(S(150), S(24)), -0.10f, col, S(3));
    }

    /* columns */
    const float pad = S(36);
    const float cardW = S(250);
    const ImVec2 cardPos(sheet.x + pad, sheet.y + S(80));
    ImGui::SetCursorScreenPos(cardPos);
    ImGui::BeginGroup();
    agentCard(s, cardW);
    ImGui::EndGroup();

    const float rightX = cardPos.x + cardW + S(50);
    const float rightW = sheetEnd.x - pad - rightX;
    const float topY = sheet.y + S(80);
    const float rightH = sheetEnd.y - S(24) - topY;
    dl->AddLine(ImVec2(rightX - S(26), topY), ImVec2(rightX - S(26), sheetEnd.y - S(24)), IM_COL32(38, 32, 22, 50), S(2));

    ImGui::SetCursorScreenPos(ImVec2(rightX, topY));
    ImGui::BeginChild("page", ImVec2(rightW, rightH), ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground);
    if (s.inLobby)
    {
        lobbyPage(s, rightW, rightH);
    }
    else if (gAsked || s.netState == PORTNET_CONNECTING)
    {
        connectingPage(s);
    }
    else
    {
        /* FIND | HOST */
        ImGui::PushFont(fontUi, S(20));
        if (ImGui::RadioButton("FIND AN OPERATION", gPage == PORT_OVERLAY_PAGE_FIND))
        {
            gPage = PORT_OVERLAY_PAGE_FIND;
            gWantRefresh = true;
        }
        ImGui::SameLine(0, S(40));
        if (ImGui::RadioButton("HOST AN OPERATION", gPage == PORT_OVERLAY_PAGE_HOST))
        {
            gPage = PORT_OVERLAY_PAGE_HOST;
        }
        ImGui::PopFont();
        ImGui::Dummy(ImVec2(0, S(10)));
        if (gPage == PORT_OVERLAY_PAGE_HOST)
        {
            hostPage(s, rightW);
        }
        else
        {
            findPage(s, rightW, rightH - S(60));
        }
    }
    ImGui::EndChild();

    /* the folder's foot: what the network last said, and how to leave */
    {
        const float y = end.y - S(42);
        char line[OV_TEXT_MAX + 8];
        snprintf(line, sizeof(line), "> %s", s.status[0] != '\0' ? s.status : "standing by");
        dl->AddText(fontType, S(19), ImVec2(sheet.x, y), INK, line);
        const char *hint = "F1 / BACK+START: CLOSE     ESC: CLOSE";
        const ImVec2 ts = fontUi->CalcTextSizeA(S(17), FLT_MAX, 0, hint);
        dl->AddText(fontUi, S(17), ImVec2(sheetEnd.x - ts.x, y + S(2)), INK_DIM, hint);
    }
    ImGui::End();

    /* leave: Esc (or the pad's B) with nothing being typed */
    if (!ImGui::IsAnyItemActive() && (ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false)))
    {
        *keepOpen = 0;
    }

    /* GE's crosshair for the pointer */
    if (ImGui::IsMousePosValid())
    {
        crosshair(ImGui::GetForegroundDrawList(), io.MousePos, S(13), CROSSHAIR);
    }
}
