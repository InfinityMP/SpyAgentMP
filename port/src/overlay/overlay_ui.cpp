/**
 * overlay_ui.cpp - the overlay's pages, drawn as an MI6 dossier (render
 * thread; reads the bridge's snapshot and model, sends commands through it).
 *
 *   CONNECTION  the agent card, then: FIND (rooms, LAN + online, an address),
 *               HOST (open a room), LOCAL (split screen); in a room: the roster,
 *               READY / START, comms
 *   GAME        the match: scenario, arena, limits, weapons, teams, health,
 *               the rules and the cheats. The host (or offline) edits; guests read
 *   PLAYER      name, character (the portraits are the cart's own), the
 *               player's aiming and sight options
 *   SETTINGS    the port's settings, page by page
 *
 * Tabs change with LB / RB (Q / E, Ctrl+Tab); SETTINGS' pages with LT / RT (Z / C).
 * Every prompt shows the glyph of the device in use (ov_pads.h).
 * A row's value changes with left / right, or a click opens its list.
 */
#include <float.h>
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "../../fast3d/glad/glad.h"
#include "imgui.h"
#include "imgui_internal.h"   /* SetKeyOwner, NavMoveRequestTryWrapping */
#include "port_net.h"
#include "port_overlay.h"
#include "port_update.h"

extern "C" int portVideoCommunityInvite(void);   /* video.c: gemp.ini community_invite */
#include "ov_bridge.h"
#include "ov_kit.h"
#include "ov_osk.h"
#include "ov_pads.h"
#include "overlay_theme.h"

using namespace ov;

namespace {

const char *const kTabs[PORT_OVERLAY_TAB_COUNT] = { "ONLINE", "GAME", "PLAYER", "SETTINGS" };
enum { PAGE_FIND = PORT_OVERLAY_PAGE_FIND, PAGE_HOST = PORT_OVERLAY_PAGE_HOST };

int gTab = PORT_OVERLAY_TAB_ONLINE;
int gPage = PAGE_FIND;
int gSetCat;
char gName[24];
char gRoomName[32];
char gAddress[64];
char gChat[OV_TEXT_MAX];
bool gWantRefresh = true;
double gLastRefresh = -100.0;
bool gAsked;                 /* we sent HOST / JOIN and are waiting */
bool gFocusChat;
bool gPicking;               /* PLAYER: the character picker is up */
/* a focused row that steps its value with left / right keeps those keys from
 * the navigation, which would otherwise also jump to the next column */
void claimLeftRight()
{
    if (!ImGui::IsItemFocused())
        return;
    const ImGuiID id = ImGui::GetItemID();
    static const ImGuiKey keys[] = { ImGuiKey_GamepadDpadLeft, ImGuiKey_GamepadDpadRight, ImGuiKey_LeftArrow, ImGuiKey_RightArrow };
    for (ImGuiKey k : keys)
        ImGui::SetKeyOwner(k, id);
}

bool gPickerFocus;
bool gWsetEdit;               /* GAME: the custom weapon set's page is up */
bool gMatchesUp;              /* GAME: the saved match settings' page is up */
bool gArenaPick;              /* ONLINE: the arena picker is up */
constexpr int LOBBY_COLS = 3;  /* ONLINE in a room: roster, the match, the chat */
int gLobbyCol = 1;            /* the column the d-pad moves in */
bool gLobbyCols;              /* this frame drew the room's columns (the footer says LT / RT) */
bool gArenaFocus;             /* ...and its first frame: focus the arena in force */
char gMatchName[24];
char gWsetName[32];
int gQuitAsk = -1;            /* the QUIT popup's id */
int gBackUsedFrame = -1;      /* a card closed on B / Esc this frame: the overlay stays */

OvModel gModel;              /* big: one copy, refreshed when the sim side changes it */
int gModelVersion;

/* Rare draws the portraits 35 x 42 per tile (front.c, the character select): 5:6 */
const float kPhotoTall = 42.0f / 35.0f;

GLuint gPhotoTex[OV_PRINTS];
bool gPhotosUp;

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

/* ---- portraits ------------------------------------------------------------------------------ */

void uploadPhotos()
{
    const OvPhoto *ph = nullptr;
    if (gPhotosUp || !ovPhotosGet(&ph))
    {
        return;
    }
    GLint bound = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &bound);
    for (int i = 0; i < OV_PRINTS; i++)
    {
        if (ph[i].rgba == nullptr)
        {
            continue;
        }
        glGenTextures(1, &gPhotoTex[i]);
        glBindTexture(GL_TEXTURE_2D, gPhotoTex[i]);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, ph[i].w, ph[i].h, 0, GL_RGBA, GL_UNSIGNED_BYTE, ph[i].rgba);
    }
    glBindTexture(GL_TEXTURE_2D, (GLuint) bound);
    gPhotosUp = true;
}

/* the dossier photo: a print with a white border; the "who?" card until the
 * portraits are in */
void photo(ImDrawList *dl, ImVec2 p, ImVec2 size, int ph, bool lit = false)
{
    const ImVec2 b(p.x + size.x, p.y + size.y);
    const float m = size.x * 0.05f;
    dl->AddRectFilled(ImVec2(p.x + S(4), p.y + S(5)), ImVec2(b.x + S(4), b.y + S(5)), IM_COL32(0, 0, 0, 60));
    dl->AddRectFilled(p, b, IM_COL32(244, 242, 234, 255));
    const ImVec2 ip(p.x + m, p.y + m), ib(b.x - m, b.y - m);
    if (ph >= 0 && ph < OV_PRINTS && gPhotoTex[ph] != 0)
    {
        /* the prints are greyscale; warm them a touch, as old photographs */
        dl->AddImage(ImTextureRef((ImTextureID) (intptr_t) gPhotoTex[ph]), ip, ib, ImVec2(0, 0), ImVec2(1, 1),
                     IM_COL32(255, 246, 226, 255));
    }
    else
    {
        dl->AddRectFilledMultiColor(ip, ib, IM_COL32(150, 150, 146, 255), IM_COL32(150, 150, 146, 255),
                                    IM_COL32(96, 96, 92, 255), IM_COL32(96, 96, 92, 255));
        const ImVec2 ts = fontUi->CalcTextSizeA(size.x * 0.4f, FLT_MAX, 0, "?");
        dl->AddText(fontUi, size.x * 0.4f, ImVec2((ip.x + ib.x - ts.x) * 0.5f, (ip.y + ib.y - ts.y) * 0.5f), IM_COL32(40, 40, 40, 255), "?");
    }
    if (lit)
    {
        dl->AddRect(ImVec2(p.x - S(3), p.y - S(3)), ImVec2(b.x + S(3), b.y + S(3)), STAMP, 0, 0, S(3));
    }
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

void section(const char *text)
{
    ImGui::Dummy(ImVec2(0, S(6)));
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(GOLD));
    ImGui::PushFont(fontUi, S(20));
    ImGui::TextUnformatted(text);
    ImGui::PopFont();
    ImGui::PopStyleColor();
    const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
    ImGui::GetWindowDrawList()->AddLine(ImVec2(a.x, b.y + S(1)), ImVec2(a.x + ImGui::GetContentRegionAvail().x, b.y + S(1)),
                                        IM_COL32(196, 154, 36, 110), S(1));
    ImGui::Dummy(ImVec2(0, S(2)));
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
void folderTab(ImDrawList *dl, ImVec2 pos, float w, float h, const char *text)
{
    const ImVec2 b(pos.x + w, pos.y + h);
    const float slant = h * 0.45f;
    dl->AddQuadFilled(ImVec2(pos.x, b.y), ImVec2(pos.x + slant, pos.y), ImVec2(b.x - slant, pos.y), b, PAPER);
    dl->AddLine(ImVec2(pos.x, b.y), ImVec2(pos.x + slant, pos.y), PAPER_EDGE, S(2));
    dl->AddLine(ImVec2(pos.x + slant, pos.y), ImVec2(b.x - slant, pos.y), PAPER_EDGE, S(2));
    dl->AddLine(ImVec2(b.x - slant, pos.y), b, PAPER_EDGE, S(2));
    const ImVec2 ts = fontUi->CalcTextSizeA(S(22), FLT_MAX, 0, text);
    dl->AddText(fontUi, S(22), ImVec2(pos.x + (w - ts.x) * 0.5f, pos.y + (h - ts.y) * 0.55f), INK, text);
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

/* the portrait for this machine's character (-1 = the slot's default: Bond) */
int myPhoto()
{
    const int c = gModel.playerChar;
    for (int i = 0; i < gModel.charCount; i++)
    {
        if (gModel.chars[i].c == c)
        {
            return gModel.chars[i].photo;
        }
    }
    return c < 0 ? 0 : 14;
}

const char *myCharName()
{
    const int c = gModel.playerChar;
    for (int i = 0; i < gModel.charCount; i++)
    {
        if (gModel.chars[i].c == c)
        {
            return gModel.chars[i].name;
        }
    }
    return "Default";
}

/* ---- a setting row: LABEL ............ <  VALUE  > ---------------------------------------- */

struct RowResult
{
    int step = 0;        /* -1 / +1 */
    int pick = -1;       /* a choice index from the list */
    bool focused = false;
    bool open = false;   /* opensPage: the body was clicked / A pressed on it */
};

RowResult choiceRow(const PortMpOvRow &r, bool editable, float width, bool opensPage = false)
{
    RowResult res;
    ImDrawList *dl = ImGui::GetWindowDrawList();
    const float h = S(38);
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const ImVec2 b(a.x + width, a.y + h);
    const bool canEdit = editable && !r.locked && r.count != 0;

    ImGui::PushID(r.key);
    ImGui::BeginDisabled(!canEdit && false);
    const bool clicked = ImGui::InvisibleButton("row", ImVec2(width, h), ImGuiButtonFlags_EnableNav);
    ImGui::EndDisabled();
    if (canEdit)
        claimLeftRight();
    const bool hov = ImGui::IsItemHovered();
    res.focused = ImGui::IsItemFocused() || hov;
    const bool lit = ImGui::IsItemFocused() || hov;

    if (lit)
    {
        dl->AddRectFilled(a, b, alpha(STAMP, 0.08f));
        dl->AddRectFilled(a, ImVec2(a.x + S(4), b.y), STAMP);
    }
    const ImU32 ink = canEdit ? INK : INK_DIM;
    const ImVec2 ls = fontUi->CalcTextSizeA(S(21), FLT_MAX, 0, r.label);
    dl->AddText(fontUi, S(21), ImVec2(a.x + S(14), a.y + (h - ls.y) * 0.5f), ink, r.label);

    const char *value = r.value[0] != '\0' ? r.value : "-";
    const ImVec2 vs = fontType->CalcTextSizeA(S(20), FLT_MAX, 0, value);
    const float arrowW = S(26);
    const float vRight = b.x - (canEdit ? arrowW : S(10));
    dl->AddText(fontType, S(20), ImVec2(vRight - vs.x - (canEdit ? S(6) : 0), a.y + (h - vs.y) * 0.5f), ink, value);
    if (canEdit)
    {
        const float cy = a.y + h * 0.5f, t = S(6);
        const float lx = vRight - vs.x - S(6) - arrowW * 0.6f;
        const float rx = b.x - arrowW * 0.5f;
        const ImU32 ac = lit ? STAMP : alpha(INK, 0.5f);
        dl->AddTriangleFilled(ImVec2(lx - t, cy), ImVec2(lx + t * 0.6f, cy - t), ImVec2(lx + t * 0.6f, cy + t), ac);
        dl->AddTriangleFilled(ImVec2(rx + t, cy), ImVec2(rx - t * 0.6f, cy - t), ImVec2(rx - t * 0.6f, cy + t), ac);

        if (clicked)
        {
            const float mx = ImGui::GetIO().MousePos.x;
            if (mx >= b.x - arrowW - S(6))
                res.step = 1;
            else if (mx >= lx - arrowW * 0.5f && mx <= lx + arrowW * 0.5f)
                res.step = -1;
            else if (opensPage)
                res.open = true;   /* its own page (the arenas' photos) */
            else if (r.count > 0 && !ImGui::GetIO().NavActive)
                ImGui::OpenPopup("choices");
            else
                res.step = 1;   /* A on a pad: the next value */
        }
        if (ImGui::IsItemFocused() && !ImGui::IsAnyItemActive())
        {
            if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow) || ImGui::IsKeyPressed(ImGuiKey_GamepadDpadLeft))
                res.step = -1;
            else if (ImGui::IsKeyPressed(ImGuiKey_RightArrow) || ImGui::IsKeyPressed(ImGuiKey_GamepadDpadRight))
                res.step = 1;
        }
    }
    else if (r.locked && lit)
    {
        const char *why = "FIXED";
        const ImVec2 ws = fontUi->CalcTextSizeA(S(15), FLT_MAX, 0, why);
        dl->AddText(fontUi, S(15), ImVec2(vRight - vs.x - ws.x - S(16), a.y + (h - ws.y) * 0.5f), alpha(STAMP, 0.7f), why);
    }

    ImGui::SetNextWindowPos(ImVec2(b.x - S(320), b.y), ImGuiCond_Appearing);
    ImGui::SetNextWindowSizeConstraints(ImVec2(S(320), 0), ImVec2(S(420), S(480)));
    if (ImGui::BeginPopup("choices"))
    {
        ImGui::PushFont(fontType, S(20));
        for (int k = 0; k < r.count; k++)
        {
            ImGui::PushID(k);
            if (ImGui::Selectable(r.choice[k], k == r.cur))
            {
                res.pick = k;
            }
            if (k == r.cur && ImGui::IsWindowAppearing())
            {
                ImGui::SetScrollHereY(0.5f);
            }
            ImGui::PopID();
        }
        ImGui::PopFont();
        ImGui::EndPopup();
    }
    ImGui::PopID();
    dl->AddLine(ImVec2(a.x, b.y), b, alpha(INK, 0.10f), S(1));
    return res;
}

/* a list row's step: the neighbouring choice, wrapping */
int stepChoice(const PortMpOvRow &r, int dir)
{
    if (r.count <= 0)
    {
        return -1;
    }
    const int cur = r.cur < 0 ? 0 : r.cur;
    return (cur + dir + r.count) % r.count;
}

/* ---- CONNECTION ----------------------------------------------------------------------------- */

void nameField(const OvSnapshot &s, float width)
{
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
    const bool typed = ImGui::IsItemDeactivatedAfterEdit();
    if ((oskField("AGENT NAME", gName, sizeof(gName), OSK_NAME) || typed) && gName[0] != '\0')
    {
        send(OV_CMD_NAME, 0, gName);
    }
    ImGui::EndDisabled();
    ImGui::PopFont();
}

void agentCard(const OvSnapshot &s, float width)
{
    ImDrawList *dl = ImGui::GetWindowDrawList();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const ImVec2 size(width * 0.8f, width * 0.8f * kPhotoTall);
    photo(dl, ImVec2(p.x + S(6), p.y + S(6)), size, myPhoto());
    ImGui::Dummy(ImVec2(width, size.y + S(18)));
    typed("%s", myCharName());
    ImGui::Dummy(ImVec2(0, S(6)));

    label("AGENT");
    nameField(s, width);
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
                                            s.searching ? "SEARCHING THE AIRWAVES..." : "NO OPERATIONS UNDER WAY. HOST ONE, OR PLAY LOCAL.");
    }

    ImGui::Dummy(ImVec2(0, S(8)));
    label("DIRECT LINE  -  THE HOST'S ADDRESS (IP OR IP:PORT)");
    ImGui::PushFont(fontType, 0.0f);
    ImGui::SetNextItemWidth(width - S(130));
    const bool enter = ImGui::InputTextWithHint("##addr", "192.168.1.20", gAddress, sizeof(gAddress),
                                                ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CharsNoBlank)
                      || oskField("THE HOST'S ADDRESS", gAddress, sizeof(gAddress), OSK_HOSTPORT);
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
    oskField("OPERATION NAME", gRoomName, sizeof(gRoomName));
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
    label("The scenario, arena and weapons are set beside the roster once the room is open: set them while the agents arrive.");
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

/* the room's roster, with READY / START and LEAVE under it */
void rosterPanel(const OvSnapshot &s, float width)
{
    char title[64];
    snprintf(title, sizeof(title), "OPERATION: %s", s.lobbyName);
    heading(title);
    label(s.isHost ? "YOU ARE THE HOST" : "HOSTED BY ANOTHER AGENT");

    const ImGuiTableFlags tf = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_BordersOuterH
                             | ImGuiTableFlags_SizingStretchProp;
    if (ImGui::BeginTable("roster", 3, tf, ImVec2(width, 0)))
    {
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, S(36));
        ImGui::TableSetupColumn("AGENT", ImGuiTableColumnFlags_WidthStretch, 2.2f);
        ImGui::TableSetupColumn("STATUS", ImGuiTableColumnFlags_WidthStretch, 1.3f);
        ImGui::PushFont(fontUi, S(17));
        ImGui::TableHeadersRow();
        ImGui::PopFont();
        for (int i = 0; i < 4; i++)
        {
            const OvMember &m = s.members[i];
            char buf[32];
            ImGui::TableNextRow(0, S(34));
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
            typed("%s%s", m.name, m.isYou ? " (YOU)" : "");
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", linkText(m, buf, sizeof(buf)));   /* the line: ping, relay */
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(m.isHost ? GOLD : m.ready ? GO : INK_DIM));
            ImGui::TextUnformatted(m.isHost ? "HOST" : m.ready ? "READY" : "NOT READY");
            ImGui::PopStyleColor();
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
    }
    else if (stampButton(s.ready ? "STAND DOWN" : "READY", !s.matchActive))
    {
        send(OV_CMD_READY, s.ready ? 0 : 1);
    }
    ImGui::SameLine();
    if (plainButton(s.isHost ? "CLOSE ROOM" : "LEAVE"))
    {
        send(OV_CMD_LEAVE);
        gAsked = false;
    }
    if (s.isHost)
    {
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
        label(s.matchActive ? "MISSION UNDER WAY" : s.memberCount < 2 ? "WAITING FOR AGENTS" : s.allReady ? "ALL AGENTS READY" : "WAITING FOR EVERY AGENT TO BE READY");
        ImGui::PopTextWrapPos();
    }
}

/* the room's chat, the width of the sheet */
void commsPanel(const OvSnapshot &s, float width, float height)
{
    label("COMMS");
    const float lineH = S(44);
    float logH = height - ImGui::GetTextLineHeightWithSpacing() - lineH - S(8);
    if (logH < S(60)) logH = S(60);
    ImGui::BeginChild("comms", ImVec2(width, logH), ImGuiChildFlags_Borders);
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
    const bool enter = ImGui::InputTextWithHint("##say", "type a message", gChat, sizeof(gChat), ImGuiInputTextFlags_EnterReturnsTrue)
                    || oskField("COMMS", gChat, sizeof(gChat));
    ImGui::PopFont();
    ImGui::SameLine();
    if ((plainButton("SEND", gChat[0] != '\0') || enter) && gChat[0] != '\0')
    {
        send(OV_CMD_SAY, 0, gChat);
        gChat[0] = '\0';
        gFocusChat = true;
    }
}

void gameTab(const OvSnapshot &s, ImVec2 at, float w, float h);
void gameRows(int fromSec, int toSec, float width);
void wsetPage(ImVec2 at, float w, float h);
void matchesPage(ImVec2 at, float w, float h);
void arenaPage(ImVec2 at, float w, float h);

/* ONLINE in a room: the roster | the match's options over the chat */
void lobbyLayout(const OvSnapshot &s, ImVec2 at, float w, float h)
{
    if (gArenaPick)
    {
        arenaPage(at, w, h);
        return;
    }
    if (gWsetEdit)
    {
        wsetPage(at, w, h);
        return;
    }
    if (gMatchesUp)
    {
        matchesPage(at, w, h);
        return;
    }
    const float gap = S(40);
    const float topH = h * 0.62f;
    const float leftW = w * 0.36f;
    const float rightX = at.x + leftW + gap;
    const float rightW = at.x + w - rightX;
    ImDrawList *dl = ImGui::GetWindowDrawList();
    const float chatY = at.y + topH + S(14);

    /* the columns: LT / RT (Z / C) move between them, a click picks one; the d-pad stays inside */
    bool switched = false;
    if (!ImGui::IsAnyItemActive() && !capturing() && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId))
    {
        if (ImGui::IsKeyPressed(ImGuiKey_GamepadL2, false) || ImGui::IsKeyPressed(ImGuiKey_Z, false))
            gLobbyCol = (gLobbyCol + LOBBY_COLS - 1) % LOBBY_COLS, switched = true;
        else if (ImGui::IsKeyPressed(ImGuiKey_GamepadR2, false) || ImGui::IsKeyPressed(ImGuiKey_C, false))
            gLobbyCol = (gLobbyCol + 1) % LOBBY_COLS, switched = true;
    }
    const ImVec2 colMin[LOBBY_COLS] = { at, ImVec2(rightX, at.y), ImVec2(at.x, chatY) };
    const ImVec2 colMax[LOBBY_COLS] = { ImVec2(at.x + leftW, at.y + topH), ImVec2(rightX + rightW, at.y + topH), ImVec2(at.x + w, at.y + h) };
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        for (int c = 0; c < LOBBY_COLS; c++)
            if (ImGui::IsMouseHoveringRect(colMin[c], colMax[c], false))
                gLobbyCol = c;
    {   /* the column in hand: a red bar on its left edge */
        const ImVec2 a = colMin[gLobbyCol];
        dl->AddRectFilled(ImVec2(a.x - S(14), a.y), ImVec2(a.x - S(10), colMax[gLobbyCol].y), STAMP);
    }

    ImGui::SetCursorScreenPos(at);
    ImGui::PushItemFlag(ImGuiItemFlags_NoNav, gLobbyCol != 0);
    ImGui::BeginChild("roster", ImVec2(leftW, topH), ImGuiChildFlags_NavFlattened, ImGuiWindowFlags_NoBackground);
    rosterPanel(s, leftW - S(8));
    ImGui::EndChild();
    ImGui::PopItemFlag();
    dl->AddLine(ImVec2(rightX - gap * 0.5f, at.y), ImVec2(rightX - gap * 0.5f, at.y + topH), IM_COL32(38, 32, 22, 50), S(2));

    ImGui::SetCursorScreenPos(ImVec2(rightX, at.y));
    ImGui::PushItemFlag(ImGuiItemFlags_NoNav, gLobbyCol != 1);
    ImGui::BeginChild("match", ImVec2(rightW, topH), ImGuiChildFlags_NavFlattened, ImGuiWindowFlags_NoBackground);
    {
        const ImVec2 top = ImGui::GetCursorPos();
        heading("THE MATCH");
        const ImVec2 below = ImGui::GetCursorPos();
        ImGui::SetCursorPos(ImVec2(top.x + rightW - S(210), top.y + S(2)));
        if (plainButton("SAVED MATCHES..."))
            gMatchesUp = true;
        ImGui::SetCursorPos(below);
    }
    if (!gModel.gameEditable && gModel.gameWhy[0] != '\0')
        label(gModel.gameWhy);
    ImGui::BeginChild("rows", ImVec2(0, 0), ImGuiChildFlags_NavFlattened, ImGuiWindowFlags_NoBackground);
    gameRows(PORT_MPOV_SEC_MATCH, PORT_MPOV_SEC_CHEATS, ImGui::GetContentRegionAvail().x - S(14));
    ImGui::EndChild();
    ImGui::EndChild();
    ImGui::PopItemFlag();

    dl->AddLine(ImVec2(at.x, chatY - S(7)), ImVec2(at.x + w, chatY - S(7)), IM_COL32(38, 32, 22, 50), S(2));
    ImGui::SetCursorScreenPos(ImVec2(at.x, chatY));
    ImGui::PushItemFlag(ImGuiItemFlags_NoNav, gLobbyCol != 2);
    ImGui::BeginChild("chat", ImVec2(w, at.y + h - chatY), ImGuiChildFlags_NavFlattened, ImGuiWindowFlags_NoBackground);
    commsPanel(s, w - S(8), at.y + h - chatY);
    ImGui::EndChild();
    ImGui::PopItemFlag();

    if (switched)
    {   /* the cursor goes to the new column's first item */
        ImGui::NavInitWindow(ImGui::GetCurrentWindow(), true);
        ImGui::SetNavCursorVisible(true);
    }
    gLobbyCols = true;
}
/* ---- ONLINE > INFINITY: the community's Discord ---------------------------------------------- */

/* GoldeneyeMP's own invite (the README's): it never expires, and joining
 * through it gives the Spy role, the one the release announcements ping */
const char *const kInviteUrl = "https://discord.gg/RSKcUhEQvj";
bool gInviteUp;                 /* the invite card is up */
bool gInviteChecked;            /* this run looked at gemp.ini's community_invite */

/* a wide card like Discord's own invite, in the dossier's colours: the
 * invitation on a dark plate, why on the paper beside it. JOIN has the focus;
 * NOT NOW and B / Esc go straight back */
void inviteModal()
{
    static const char *const kId = "##invite";
    if (!gInviteUp)
        return;
    if (!ImGui::IsPopupOpen(kId))
        ImGui::OpenPopup(kId);
    const ImVec2 disp = ImGui::GetIO().DisplaySize;
    const ImVec2 size(S(1000), S(440));
    ImGui::SetNextWindowPos(ImVec2(disp.x * 0.5f, disp.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(size);
    ImGui::PushStyleColor(ImGuiCol_PopupBg, ImGui::ColorConvertU32ToFloat4(PAPER_LT));
    ImGui::PushStyleColor(ImGuiCol_Border, ImGui::ColorConvertU32ToFloat4(PAPER_EDGE));
    ImGui::PushStyleColor(ImGuiCol_ModalWindowDimBg, ImVec4(0.02f, 0.02f, 0.02f, 0.62f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, S(2));
    const bool open = ImGui::BeginPopupModal(kId, nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove
                                                                | ImGuiWindowFlags_NoSavedSettings);
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(3);
    if (!open)
        return;

    ImDrawList *dl = ImGui::GetWindowDrawList();
    const ImVec2 wp = ImGui::GetWindowPos();
    const float leftW = size.x * 0.44f, pad = S(40);
    bool close = false;

    /* left: the invitation */
    dl->AddRectFilled(wp, ImVec2(wp.x + leftW, wp.y + size.y), IM_COL32(30, 28, 24, 255));
    dl->AddRectFilled(wp, ImVec2(wp.x + size.x, wp.y + S(6)), STAMP);
    for (int i = 0; i < 9; i++)   /* a faint crosshair behind the name: the gun barrel's rings */
        dl->AddCircle(ImVec2(wp.x + leftW * 0.72f, wp.y + size.y * 0.42f), S(40) + i * S(26), IM_COL32(222, 211, 170, 12 + (i % 2) * 6), 0, S(2));
    ImGui::SetCursorPos(ImVec2(pad, S(58)));
    ImGui::BeginGroup();
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(GOLD));
    ImGui::PushFont(fontUi, S(18));
    ImGui::TextUnformatted("YOU'VE BEEN INVITED TO JOIN");
    ImGui::PopFont();
    ImGui::PopStyleColor();
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(PAPER_LT));
    ImGui::PushFont(fontUi, S(64));
    ImGui::TextUnformatted("INFINITY");
    ImGui::PopFont();
    ImGui::PushFont(fontType, S(18));
    ImGui::TextUnformatted("GoldeneyeMP's home on Discord");
    ImGui::PopFont();
    ImGui::PopStyleColor();
    ImGui::Dummy(ImVec2(0, S(46)));
    if (stampButton("JOIN THE DISCORD SERVER", true, ImVec2(leftW - pad * 2, 0)))
    {
        send(OV_CMD_OPEN_URL, 0, kInviteUrl);
        close = true;
    }
    ImGui::SetItemDefaultFocus();
    ImGui::EndGroup();

    /* right: why */
    const float rx = leftW + pad;
    ImGui::SetCursorPos(ImVec2(rx, S(58)));
    ImGui::BeginGroup();
    ImGui::PushTextWrapPos(size.x - pad);
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(GOLD));
    ImGui::PushFont(fontUi, S(22));
    ImGui::TextUnformatted("FIND OTHER AGENTS");
    ImGui::PopFont();
    ImGui::PopStyleColor();
    ImGui::Dummy(ImVec2(0, S(6)));
    ImGui::PushFont(fontType, S(20));
    ImGui::TextWrapped("Players meet on the Infinity Discord to set up matches, get help, and hear about new "
                       "releases first. Joining through this invite gives you the Spy role, so release "
                       "announcements reach you.");
    ImGui::Dummy(ImVec2(0, S(8)));
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(STAMP));
    ImGui::TextWrapped("Don't ask for or share ROMs there.");
    ImGui::PopStyleColor();
    ImGui::PopFont();
    ImGui::PopTextWrapPos();
    ImGui::EndGroup();
    ImGui::SetCursorPos(ImVec2(rx, size.y - S(100)));
    if (plainButton("NOT NOW"))
        close = true;
    ImGui::SetCursorPos(ImVec2(rx, size.y - S(46)));
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(INK_DIM));
    ImGui::PushFont(fontType, S(17));
    ImGui::TextUnformatted("discord.gg/RSKcUhEQvj");
    ImGui::PopFont();
    ImGui::PopStyleColor();

    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false))
    {
        close = true;
        gBackUsedFrame = ImGui::GetFrameCount();
    }
    if (close)
    {
        gInviteUp = false;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

void connectionTab(const OvSnapshot &s, ImVec2 at, float w, float h)
{
    if (!gInviteChecked && gModelVersion != 0)
    {   /* the first visit to ONLINE: the invite, once per install (gemp.ini
         * community_invite, set as soon as it shows), never over a match */
        gInviteChecked = true;
        if (!portVideoCommunityInvite() && !gModel.onlineMatch)
        {
            gInviteUp = true;
            send(OV_CMD_INVITE_SEEN);
        }
    }
    inviteModal();
    if (s.inLobby)
    {
        lobbyLayout(s, at, w, h);
        return;
    }
    gArenaPick = gWsetEdit = gMatchesUp = false;   /* the room's pages went with it */
    const float cardW = S(250);
    ImGui::SetCursorScreenPos(at);
    ImGui::BeginGroup();
    agentCard(s, cardW);
    ImGui::EndGroup();
    /* the foot of the agent's column: the community's invite card */
    ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + h - S(48)));
    if (ImGui::Button("DISCORD", ImVec2(cardW, 0)))
        gInviteUp = true;

    const float rightX = at.x + cardW + S(50);
    const float rightW = at.x + w - rightX;
    ImGui::GetWindowDrawList()->AddLine(ImVec2(rightX - S(26), at.y), ImVec2(rightX - S(26), at.y + h), IM_COL32(38, 32, 22, 50), S(2));

    ImGui::SetCursorScreenPos(ImVec2(rightX, at.y));
    ImGui::BeginChild("page", ImVec2(rightW, h), ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground);
    if (gAsked || s.netState == PORTNET_CONNECTING)
    {
        connectingPage(s);
    }
    else
    {
        ImGui::PushFont(fontUi, S(20));

        if (ImGui::RadioButton("FIND", gPage == PAGE_FIND))
        {
            gPage = PAGE_FIND;
            gWantRefresh = true;
        }
        if (gPage == PAGE_FIND)
            ImGui::SetItemDefaultFocus();
        ImGui::SameLine(0, S(40));
        if (ImGui::RadioButton("HOST", gPage == PAGE_HOST))
        {
            gPage = PAGE_HOST;
        }
        if (gPage == PAGE_HOST)
            ImGui::SetItemDefaultFocus();
        ImGui::PopFont();
        ImGui::Dummy(ImVec2(0, S(10)));
        if (gPage == PAGE_HOST)
            hostPage(s, rightW);
        else
            findPage(s, rightW, h - S(60));
    }
    ImGui::EndChild();
}

/* ---- GAME ---------------------------------------------------------------------------------- */

void gameRows(int fromSec, int toSec, float width)
{
    static const char *const secNames[] = { "THE MATCH", "THE AGENTS", "RULES OF ENGAGEMENT", "Q BRANCH SPECIALS" };
    int last = -1;
    for (int i = 0; i < gModel.gameCount; i++)
    {
        const PortMpOvRow &r = gModel.game[i];
        if (r.section < fromSec || r.section > toSec)
        {
            continue;
        }
        if (r.section != last)
        {
            last = r.section;
            section(secNames[r.section]);
        }
        if (strcmp(r.key, "weapons") == 0 && r.count > 0)
        {   /* the Weapons row ends with CUSTOM: the set built on its own page */
            PortMpOvRow w = r;
            int custom = -1;
            for (int k = 0; k < w.count; k++)
                if (w.values[k] == 14) custom = k;
            if (custom < 0 && w.count < PORT_MPOV_CHOICES)
            {
                custom = w.count++;
                w.values[custom] = 14;
                snprintf(w.choice[custom], sizeof(w.choice[custom]), "%s", "Custom...");
            }
            else if (custom >= 0)
            {
                snprintf(w.choice[custom], sizeof(w.choice[custom]), "%s", "Custom...");
            }
            const RowResult res = choiceRow(w, gModel.gameEditable != 0, width);
            int pick = res.pick >= 0 ? res.pick : res.step != 0 ? stepChoice(w, res.step) : -1;
            if (pick >= 0 && pick == custom)
            {
                send(OV_CMD_WSET_EDIT, 1);   /* CUSTOM: start from the set in force, and use it */
                gWsetEdit = true;
            }
            else if (pick >= 0)
            {
                send(OV_CMD_GAMESET, w.values[pick], w.key);
            }
            continue;
        }
        const bool arena = strcmp(r.key, "level") == 0;
        const RowResult res = choiceRow(r, gModel.gameEditable != 0, width, arena);
        if (res.open)
        {
            gArenaPick = true;
            gArenaFocus = true;
            continue;
        }
        int pick = res.pick;
        if (res.step != 0)
        {
            pick = stepChoice(r, res.step);
        }
        if (pick >= 0 && pick < r.count)
        {
            send(OV_CMD_GAMESET, r.values[pick], r.key);
        }
    }
}

/* a custom set's slot: SLOT n ........ <  WEAPON  >, a click lists the catalogue */
void weaponSlot(int slot, float width, bool editable)
{
    ImDrawList *dl = ImGui::GetWindowDrawList();
    const float h = S(38);
    const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + width, a.y + h);
    const int item = gModel.wsetItems[slot];
    int cur = -1;
    for (int k = 0; k < gModel.weaponCount; k++)
        if (gModel.weapons[k].item == item) cur = k;
    ImGui::PushID(slot);
    const bool clicked = ImGui::InvisibleButton("slot", ImVec2(width, h), ImGuiButtonFlags_EnableNav);
    if (editable)
        claimLeftRight();
    const bool lit = ImGui::IsItemHovered() || ImGui::IsItemFocused();
    if (lit)
    {
        dl->AddRectFilled(a, b, alpha(STAMP, 0.08f));
        dl->AddRectFilled(a, ImVec2(a.x + S(4), b.y), STAMP);
    }
    char label[32];
    snprintf(label, sizeof(label), "SLOT %d%s", slot + 1, slot == 0 ? "  (WEAKEST)" : slot == 7 ? "  (STRONGEST)" : "");
    const ImVec2 ls = fontUi->CalcTextSizeA(S(21), FLT_MAX, 0, label);
    dl->AddText(fontUi, S(21), ImVec2(a.x + S(14), a.y + (h - ls.y) * 0.5f), editable ? INK : INK_DIM, label);
    const char *name = cur >= 0 ? gModel.weapons[cur].name : "-";
    const ImVec2 vs = fontType->CalcTextSizeA(S(20), FLT_MAX, 0, name);
    dl->AddText(fontType, S(20), ImVec2(b.x - S(32) - vs.x, a.y + (h - vs.y) * 0.5f), editable ? INK : INK_DIM, name);
    if (editable && gModel.weaponCount > 0)
    {
        const float cy = a.y + h * 0.5f, t = S(6), lx = b.x - S(44) - vs.x, rx = b.x - S(13);
        const ImU32 ac = lit ? STAMP : alpha(INK, 0.5f);
        dl->AddTriangleFilled(ImVec2(lx - t, cy), ImVec2(lx + t * 0.6f, cy - t), ImVec2(lx + t * 0.6f, cy + t), ac);
        dl->AddTriangleFilled(ImVec2(rx + t, cy), ImVec2(rx - t * 0.6f, cy - t), ImVec2(rx - t * 0.6f, cy + t), ac);
        int step = 0;
        if (clicked)
        {
            const float mx = ImGui::GetIO().MousePos.x;
            if (ImGui::GetIO().NavActive || mx >= b.x - S(30)) step = 1;
            else if (mx <= lx + S(14) && mx >= lx - S(20)) step = -1;
            else ImGui::OpenPopup("weapons");
        }
        if (ImGui::IsItemFocused() && !ImGui::IsAnyItemActive())
        {
            if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow) || ImGui::IsKeyPressed(ImGuiKey_GamepadDpadLeft)) step = -1;
            else if (ImGui::IsKeyPressed(ImGuiKey_RightArrow) || ImGui::IsKeyPressed(ImGuiKey_GamepadDpadRight)) step = 1;
        }
        int pick = -1;
        if (step != 0)
            pick = ((cur < 0 ? 0 : cur) + step + gModel.weaponCount) % gModel.weaponCount;
        ImGui::SetNextWindowSizeConstraints(ImVec2(S(320), 0), ImVec2(S(420), S(480)));
        if (ImGui::BeginPopup("weapons"))
        {
            ImGui::PushFont(fontType, S(20));
            for (int k = 0; k < gModel.weaponCount; k++)
            {
                ImGui::PushID(k);
                if (ImGui::Selectable(gModel.weapons[k].name, k == cur)) pick = k;
                if (k == cur && ImGui::IsWindowAppearing()) ImGui::SetScrollHereY(0.5f);
                ImGui::PopID();
            }
            ImGui::PopFont();
            ImGui::EndPopup();
        }
        if (pick >= 0)
        {
            send(OV_CMD_WSET_SLOT, slot * 1000 + gModel.weapons[pick].item);
            gModel.wsetItems[slot] = gModel.weapons[pick].item;   /* shown at once */
        }
    }
    ImGui::PopID();
    dl->AddLine(ImVec2(a.x, b.y), b, alpha(INK, 0.10f), S(1));
}

void wsetPage(ImVec2 at, float w, float h)
{
    const bool editable = gModel.gameEditable != 0;
    const float colW = (w - S(40)) * 0.5f;
    ImGui::SetCursorScreenPos(at);
    ImGui::BeginChild("wset", ImVec2(colW, h), ImGuiChildFlags_NavFlattened, ImGuiWindowFlags_NoBackground);
    heading("CUSTOM WEAPON SET");
    label(gModel.wsetCustom ? "IN USE FOR THE NEXT MATCH" : "NOT IN USE: PICK A SLOT TO USE IT");
    ImGui::Dummy(ImVec2(0, S(6)));
    for (int k = 0; k < 8; k++)
        weaponSlot(k, colW - S(14), editable);
    ImGui::Dummy(ImVec2(0, S(14)));
    if (plainButton("< BACK TO THE MATCH"))
        gWsetEdit = false;
    ImGui::EndChild();

    ImGui::SetCursorScreenPos(ImVec2(at.x + colW + S(40), at.y));
    ImGui::BeginChild("wsets", ImVec2(colW, h), ImGuiChildFlags_NavFlattened, ImGuiWindowFlags_NoBackground);
    section("SAVED SETS");
    if (gModel.savedCount == 0)
        typed("%s", "None yet.");
    for (int k = 0; k < gModel.savedCount; k++)
    {
        ImGui::PushID(k);
        const bool current = strcmp(gModel.saved[k], gModel.savedCurrent) == 0;
        ImGui::PushFont(fontType, S(20));
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(gModel.saved[k]);
        ImGui::PopFont();
        if (current)
        {
            ImGui::SameLine();
            label("(LOADED)");
        }
        ImGui::SameLine(colW - S(210));
        if (plainButton("LOAD", editable))
            send(OV_CMD_WSET_LOAD, 0, gModel.saved[k]);
        ImGui::SameLine();
        if (plainButton("DELETE"))
            send(OV_CMD_WSET_DELETE, 0, gModel.saved[k]);
        ImGui::PopID();
    }
    section("SAVE THIS SET");
    ImGui::PushFont(fontType, S(22));
    ImGui::SetNextItemWidth(colW - S(140));
    const bool enter = ImGui::InputTextWithHint("##wsname", "SNIPERS ONLY", gWsetName, sizeof(gWsetName), ImGuiInputTextFlags_EnterReturnsTrue)
                    || oskField("SET NAME", gWsetName, sizeof(gWsetName));
    ImGui::PopFont();
    ImGui::SameLine();
    if ((plainButton("SAVE", gWsetName[0] != '\0') || enter) && gWsetName[0] != '\0')
    {
        send(OV_CMD_WSET_SAVE, 0, gWsetName);
        gWsetName[0] = '\0';
    }
    ImGui::EndChild();
}

/* GAME > SAVED MATCHES: the settings in force saved by name, and loaded back */
void matchesPage(ImVec2 at, float w, float h)
{
    const bool editable = gModel.gameEditable != 0;
    ImGui::SetCursorScreenPos(at);
    ImGui::BeginChild("matches", ImVec2(w, h), ImGuiChildFlags_NavFlattened, ImGuiWindowFlags_NoBackground);
    heading("SAVED MATCHES");
    label(editable ? "LOAD PUTS ONE IN FORCE: SCENARIO, ARENA, LIMITS, WEAPONS, TEAMS, HEALTH, RULES"
                   : gModel.gameWhy);
    ImGui::Dummy(ImVec2(0, S(6)));
    if (gModel.matchCount == 0)
        typed("%s", "None yet.");
    for (int k = 0; k < gModel.matchCount; k++)
    {
        ImGui::PushID(k);
        ImGui::PushFont(fontType, S(20));
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(gModel.matches[k]);
        ImGui::PopFont();
        if (strcmp(gModel.matches[k], gModel.matchCurrent) == 0)
        {
            ImGui::SameLine();
            label("(LOADED)");
        }
        ImGui::SameLine(w - S(230));
        if (plainButton("LOAD", editable))
            send(OV_CMD_MATCH_LOAD, 0, gModel.matches[k]);
        ImGui::SameLine();
        if (plainButton("DELETE"))
            send(OV_CMD_MATCH_DELETE, 0, gModel.matches[k]);
        ImGui::PopID();
    }
    section("SAVE THE MATCH IN FORCE");
    ImGui::PushFont(fontType, S(22));
    ImGui::SetNextItemWidth(w - S(180));
    const bool enter = ImGui::InputTextWithHint("##mname", "QUICK DUEL", gMatchName, sizeof(gMatchName), ImGuiInputTextFlags_EnterReturnsTrue)
                    || oskField("MATCH NAME", gMatchName, sizeof(gMatchName));
    ImGui::PopFont();
    ImGui::SameLine();
    if ((plainButton("SAVE", gMatchName[0] != '\0') || enter) && gMatchName[0] != '\0')
    {
        send(OV_CMD_MATCH_SAVE, 0, gMatchName);
        gMatchName[0] = '\0';
    }
    ImGui::Dummy(ImVec2(0, S(14)));
    if (plainButton("< BACK TO THE MATCH"))
        gMatchesUp = false;
    ImGui::EndChild();
}

/* ONLINE > the Arena row: Rare's stage select photos, as the character picker */
void arenaPage(ImVec2 at, float w, float h)
{
    const PortMpOvRow *row = nullptr;
    for (int i = 0; i < gModel.gameCount; i++)
        if (strcmp(gModel.game[i].key, "level") == 0) row = &gModel.game[i];
    const bool editable = gModel.gameEditable != 0 && row != nullptr && !row->locked;

    ImGui::SetCursorScreenPos(at);
    heading("SELECT AN ARENA");
    if (!editable && gModel.gameWhy[0] != '\0')
        label(gModel.gameWhy);
    const float gridTop = ImGui::GetCursorScreenPos().y;
    ImGui::SetCursorScreenPos(ImVec2(at.x, gridTop));
    ImGui::BeginChild("arenas", ImVec2(w, at.y + h - gridTop - S(50)), ImGuiChildFlags_NavFlattened, ImGuiWindowFlags_NoBackground);
    ImDrawList *dl = ImGui::GetWindowDrawList();
    const float avail = ImGui::GetContentRegionAvail().x - S(16);
    const float x0 = ImGui::GetCursorScreenPos().x;
    const float cell = S(216), cellH = cell * 44.0f / 68.0f, nameH = S(34), minGap = S(22);
    int cols = (int) ((avail + minGap) / (cell + minGap));
    if (cols < 1) cols = 1;
    const float gap = cols > 1 ? (avail - cell * (float) cols) / (float) (cols - 1) : 0.0f;
    int picked = -1;
    for (int k = 0; row != nullptr && k < row->count; k++)
    {
        const int arena = row->values[k];
        if (k % cols != 0)
            ImGui::SameLine(0, gap);
        else
            ImGui::SetCursorScreenPos(ImVec2(x0, ImGui::GetCursorScreenPos().y + (k > 0 ? S(12) : S(4))));
        const ImVec2 p = ImGui::GetCursorScreenPos();
        ImGui::PushID(k);
        if (ImGui::InvisibleButton("a", ImVec2(cell, cellH + nameH), ImGuiButtonFlags_EnableNav) && editable)
            picked = arena;
        const bool lit = ImGui::IsItemHovered() || ImGui::IsItemFocused();
        if (gArenaFocus && k == row->cur)
        {
            ImGui::SetKeyboardFocusHere(-1);
            ImGui::SetScrollHereY(0.4f);
            gArenaFocus = false;
        }
        ImGui::PopID();
        photo(dl, p, ImVec2(cell, cellH), arena >= 0 && arena < OV_ARENAS ? OV_PHOTOS + arena : -1, lit || k == row->cur);
        const float fs = S(17);
        const char *name = row->choice[k];
        const ImVec2 ts = fontType->CalcTextSizeA(fs, FLT_MAX, 0, name);
        dl->AddText(fontType, fs, ImVec2(p.x + (cell - ts.x) * 0.5f, p.y + cellH + S(9)), lit ? STAMP : INK, name);
    }
    gArenaFocus = false;
    ImGui::Dummy(ImVec2(0, S(10)));
    ImGui::EndChild();
    ImGui::SetCursorScreenPos(ImVec2(at.x, ImGui::GetCursorScreenPos().y + S(8)));
    if (plainButton("< BACK TO THE MATCH"))
        gArenaPick = false;
    if (picked >= 0)
    {
        send(OV_CMD_GAMESET, picked, "level");
        gArenaPick = false;
    }
}
void gameTab(const OvSnapshot &s, ImVec2 at, float w, float h)
{
    (void) s;
    if (gWsetEdit)
    {
        wsetPage(at, w, h);
        return;
    }
    if (gMatchesUp)
    {
        matchesPage(at, w, h);
        return;
    }
    float top = at.y;
    if (!gModel.gameEditable && gModel.gameWhy[0] != '\0')
    {
        ImDrawList *dl = ImGui::GetWindowDrawList();
        const ImVec2 c(at.x + w - S(200), at.y + S(4));
        stampText(dl, fontUi, S(22), c, alpha(STAMP, 0.75f), -0.04f, gModel.gameWhy);
        top += S(26);
    }
    const float colW = (w - S(40)) * 0.5f;
    ImGui::SetCursorScreenPos(ImVec2(at.x, top));
    ImGui::BeginChild("match", ImVec2(colW, at.y + h - top), ImGuiChildFlags_NavFlattened, ImGuiWindowFlags_NoBackground);
    gameRows(PORT_MPOV_SEC_MATCH, PORT_MPOV_SEC_PLAYERS, colW - S(14));
    ImGui::Dummy(ImVec2(0, S(12)));
    if (plainButton("SAVED MATCHES..."))
        gMatchesUp = true;
    ImGui::EndChild();
    ImGui::SetCursorScreenPos(ImVec2(at.x + colW + S(40), top));
    ImGui::BeginChild("rules", ImVec2(colW, at.y + h - top), ImGuiChildFlags_NavFlattened, ImGuiWindowFlags_NoBackground);
    gameRows(PORT_MPOV_SEC_RULES, PORT_MPOV_SEC_CHEATS, colW - S(14));
    ImGui::EndChild();
}

/* ---- PLAYER -------------------------------------------------------------------------------- */

void pickerPage(ImVec2 at, float w, float h)
{
    ImGui::SetCursorScreenPos(at);
    heading("SELECT AN AGENT");
    const float gridTop = ImGui::GetCursorScreenPos().y;
    ImGui::SetCursorScreenPos(ImVec2(at.x, gridTop));
    ImGui::BeginChild("picker", ImVec2(w, at.y + h - gridTop), ImGuiChildFlags_NavFlattened, ImGuiWindowFlags_NoBackground);
    ImDrawList *dl = ImGui::GetWindowDrawList();
    const float avail = ImGui::GetContentRegionAvail().x - S(16);   /* the scrollbar's room */
    const float x0 = ImGui::GetCursorScreenPos().x;
    int picked = -1;

    /* the cast with a portrait of their own: photo cards, spread across the sheet */
    {
        const float cell = S(132), cellH = cell * kPhotoTall, nameH = S(46), minGap = S(20);
        int cols = (int) ((avail + minGap) / (cell + minGap));
        if (cols < 1) cols = 1;
        const float gap = cols > 1 ? (avail - cell * (float) cols) / (float) (cols - 1) : 0.0f;
        int n = 0;
        for (int i = 0; i < gModel.charCount; i++)
        {
            const auto &c = gModel.chars[i];
            if (c.photo == 14)   /* the "who?" print: listed below */
            {
                continue;
            }
            if (n % cols != 0)
                ImGui::SameLine(0, gap);
            else
                ImGui::SetCursorScreenPos(ImVec2(x0, ImGui::GetCursorScreenPos().y + (n > 0 ? S(10) : S(4))));
            n++;
            const ImVec2 p = ImGui::GetCursorScreenPos();
            ImGui::PushID(i);
            if (ImGui::InvisibleButton("c", ImVec2(cell, cellH + nameH), ImGuiButtonFlags_EnableNav))
                picked = c.c;
            const bool lit = ImGui::IsItemHovered() || ImGui::IsItemFocused();
            if (gPickerFocus && c.c == gModel.playerChar)
            {
                ImGui::SetKeyboardFocusHere(-1);
                ImGui::SetScrollHereY(0.4f);
                gPickerFocus = false;
            }
            ImGui::PopID();
            photo(dl, p, ImVec2(cell, cellH), c.photo, lit || c.c == gModel.playerChar);
            /* the name, centred, on up to two lines ("Bond / (Boiler Suit)") */
            const float fs = S(16);
            const char *name = c.name;
            const char *brk = nullptr;
            if (fontType->CalcTextSizeA(fs, FLT_MAX, 0, name).x > cell + S(10))
            {
                brk = strchr(name, '(');
                if (brk == nullptr || brk == name) brk = strrchr(name, ' ');
            }
            const ImU32 ink = lit ? STAMP : INK;
            const char *lines[2][2] = { { name, brk != nullptr ? brk : nullptr }, { brk, nullptr } };
            for (int l = 0; l < (brk != nullptr ? 2 : 1); l++)
            {
                const char *b = lines[l][0], *e = lines[l][1];
                while (b != nullptr && *b == ' ') b++;
                const ImVec2 ts = fontType->CalcTextSizeA(fs, FLT_MAX, 0, b, e);
                dl->AddText(fontType, fs, ImVec2(p.x + (cell - ts.x) * 0.5f, p.y + cellH + S(8) + (float) l * fs * 1.1f), ink, b, e);
            }
        }
    }

    /* everyone else: Rare gives them all the same "who?" print, so names only */
    ImGui::SetCursorScreenPos(ImVec2(x0, ImGui::GetCursorScreenPos().y + S(18)));
    section("THE REST OF THE CAST");
    {
        const float tw = S(214), th = S(44), minGap = S(14);
        int cols = (int) ((avail + minGap) / (tw + minGap));
        if (cols < 1) cols = 1;
        const float gap = cols > 1 ? (avail - tw * (float) cols) / (float) (cols - 1) : 0.0f;
        int n = 0;
        for (int i = 0; i < gModel.charCount; i++)
        {
            const auto &c = gModel.chars[i];
            if (c.photo != 14)
            {
                continue;
            }
            if (n % cols != 0)
                ImGui::SameLine(0, gap);
            else
                ImGui::SetCursorScreenPos(ImVec2(x0, ImGui::GetCursorScreenPos().y + (n > 0 ? S(4) : S(6))));
            n++;
            const ImVec2 p = ImGui::GetCursorScreenPos();
            const ImVec2 b(p.x + tw, p.y + th);
            ImGui::PushID(i);
            if (ImGui::InvisibleButton("r", ImVec2(tw, th), ImGuiButtonFlags_EnableNav))
                picked = c.c;
            const bool lit = ImGui::IsItemHovered() || ImGui::IsItemFocused();
            if (gPickerFocus && c.c == gModel.playerChar)
            {
                ImGui::SetKeyboardFocusHere(-1);
                ImGui::SetScrollHereY(0.4f);
                gPickerFocus = false;
            }
            ImGui::PopID();
            const bool mine = c.c == gModel.playerChar;
            dl->AddRectFilled(p, b, mine ? IM_COL32(244, 242, 234, 255) : alpha(IM_COL32(244, 242, 234, 255), 0.55f));
            dl->AddRect(p, b, lit || mine ? STAMP : alpha(INK, 0.25f), 0, 0, lit || mine ? S(2) : S(1));
            const float fs = S(17);
            ImGui::PushClipRect(p, b, true);
            const ImVec2 ts = fontType->CalcTextSizeA(fs, FLT_MAX, 0, c.name);
            dl->AddText(fontType, fs, ImVec2(p.x + S(12), p.y + (th - ts.y) * 0.5f), lit ? STAMP : INK, c.name);
            ImGui::PopClipRect();
        }
    }
    ImGui::Dummy(ImVec2(0, S(10)));
    if (picked >= 0)
    {
        send(OV_CMD_CHAR, picked);
        gModel.playerChar = picked;   /* shown at once; the model confirms */
        gPicking = false;
    }
    ImGui::EndChild();
}

/* PLAYER > PROFILE: a seat's name in a match, its controls and its agent, kept by name */
char gProfName[24];
int gProfAt[PORT_MPOV_CHOICES];   /* the profile row's choices -> profile indices (-1 = none) */
int gProfDelAsk = -1;
char gProfDelName[24];

void profileSection(float rw)
{
    section("PROFILE");
    label("KEEPS THE NAME SHOWN IN A MATCH, THE CONTROLS AND THE AGENT");
    if (!gModel.profSeatFixed)
    {   /* split screen: whose */
        static PortMpOvRow r;
        memset(&r, 0, sizeof(r));
        snprintf(r.key, sizeof(r.key), "%s", "prof_seat");
        snprintf(r.label, sizeof(r.label), "%s", "PLAYER");
        r.count = 4;
        for (int k = 0; k < 4; k++)
            snprintf(r.choice[k], sizeof(r.choice[k]), "PLAYER %d", k + 1);
        r.cur = gModel.profSeat;
        snprintf(r.value, sizeof(r.value), "%s", r.choice[r.cur]);
        const RowResult res = choiceRow(r, true, rw);
        const int to = res.pick >= 0 ? res.pick : res.step != 0 ? stepChoice(r, res.step) : -1;
        if (to >= 0 && to != r.cur)
            send(OV_CMD_PROF_SEAT, to);
    }
    {
        static PortMpOvRow r;
        memset(&r, 0, sizeof(r));
        snprintf(r.key, sizeof(r.key), "%s", "prof_name");
        snprintf(r.label, sizeof(r.label), "%s", "PROFILE");
        snprintf(r.choice[0], sizeof(r.choice[0]), "%s", "NONE");
        gProfAt[0] = -1;
        r.count = 1;
        r.cur = 0;
        for (int k = 0; k < gModel.profCount && r.count < PORT_MPOV_CHOICES; k++)
        {
            const int seat = gModel.profiles[k].seat;
            if (seat >= 0 && seat != gModel.profSeat)
                snprintf(r.choice[r.count], sizeof(r.choice[0]), "%s (P%d)", gModel.profiles[k].name, seat + 1);
            else
                snprintf(r.choice[r.count], sizeof(r.choice[0]), "%s", gModel.profiles[k].name);
            if (strcmp(gModel.profiles[k].name, gModel.profActive) == 0)
                r.cur = r.count;
            gProfAt[r.count++] = k;
        }
        snprintf(r.value, sizeof(r.value), "%s", r.choice[r.cur]);
        const RowResult res = choiceRow(r, true, rw);
        const int to = res.pick >= 0 ? res.pick : res.step != 0 ? stepChoice(r, res.step) : -1;
        if (to >= 0 && to != r.cur)
        {
            if (gProfAt[to] < 0)
                send(OV_CMD_PROF_CLEAR);
            else
                send(OV_CMD_PROF_LOAD, 0, gModel.profiles[gProfAt[to]].name);
        }
    }
    ImGui::Dummy(ImVec2(0, S(6)));
    ImGui::PushFont(fontType, S(22));
    ImGui::SetNextItemWidth(rw - S(140));
    const bool enter = ImGui::InputTextWithHint("##profname", gModel.profActive[0] != '\0' ? gModel.profActive : "NEW PROFILE",
                                                gProfName, sizeof(gProfName), ImGuiInputTextFlags_EnterReturnsTrue)
                    || oskField("PROFILE NAME", gProfName, sizeof(gProfName), OSK_NAME);
    ImGui::PopFont();
    ImGui::SameLine();
    if ((plainButton("SAVE", gProfName[0] != '\0') || enter) && gProfName[0] != '\0')
    {
        send(OV_CMD_PROF_SAVE, 0, gProfName);
        gProfName[0] = '\0';
    }
    if (gModel.profActive[0] != '\0')
    {
        char lab[48];
        snprintf(lab, sizeof(lab), "DELETE \"%s\"", gModel.profActive);
        if (plainButton(lab) && gProfDelAsk < 0)
        {
            static char text[96];
            snprintf(gProfDelName, sizeof(gProfDelName), "%s", gModel.profActive);
            snprintf(text, sizeof(text), "%s and its match stats are deleted. The settings in use stay as they are.", gProfDelName);
            PopupDesc d;
            d.title = "DELETE THE PROFILE?";
            d.text = text;
            d.buttons[0].label = "DELETE";
            d.buttons[0].primary = true;
            d.buttons[1].label = "KEEP";
            d.buttonCount = 2;
            d.cancelButton = 1;
            gProfDelAsk = popup(d);
        }
    }
    if (gProfDelAsk >= 0)
    {
        const int a = result(gProfDelAsk);
        if (a == 0)
            send(OV_CMD_PROF_DELETE, 0, gProfDelName);
        if (a != -1)
            gProfDelAsk = -1;
    }
}

void playerTab(const OvSnapshot &s, ImVec2 at, float w, float h)
{
    if (gPicking)
    {
        pickerPage(at, w, h);
        return;
    }
    ImDrawList *dl = ImGui::GetWindowDrawList();
    const float cardW = S(270);
    ImGui::SetCursorScreenPos(at);
    ImGui::BeginGroup();
    {
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const ImVec2 card(cardW, cardW * kPhotoTall);
        const bool hit = ImGui::InvisibleButton("photo", card, ImGuiButtonFlags_EnableNav);
        const bool lit = ImGui::IsItemHovered() || ImGui::IsItemFocused();
        photo(dl, p, card, myPhoto(), lit);
        if (lit)
        {
            stampText(dl, fontUi, S(24), ImVec2(p.x + cardW * 0.5f, p.y + card.y - S(30)), alpha(STAMP, 0.85f), -0.06f, "CHANGE AGENT");
        }
        if (hit)
        {
            gPicking = true;
            gPickerFocus = true;
        }
    }
    ImGui::Dummy(ImVec2(0, S(10)));
    ImGui::PushFont(fontUi, S(26));
    ImGui::TextUnformatted(myCharName());
    ImGui::PopFont();
    label(gModel.playerChar < 0 ? "THE SLOT'S OWN AGENT" : "CHOSEN AGENT");
    ImGui::EndGroup();

    const float rightX = at.x + cardW + S(60);
    const float rightW = at.x + w - rightX;
    ImGui::SetCursorScreenPos(ImVec2(rightX, at.y));
    ImGui::BeginChild("player", ImVec2(rightW, h), ImGuiChildFlags_NavFlattened, ImGuiWindowFlags_NoBackground);
    section("IDENTITY");
    label("AGENT NAME  -  SHOWN TO THE OTHER AGENTS");
    nameField(s, rightW * 0.6f);
    ImGui::Dummy(ImVec2(0, S(6)));
    if (plainButton("CHOOSE AN AGENT..."))
    {
        gPicking = true;
        gPickerFocus = true;
    }
    section("AIM AND SIGHT");
    for (int i = 0; i < gModel.quickCount; i++)
    {
        const PortMpOvRow &r = gModel.quick[i];
        const RowResult res = choiceRow(r, true, rightW - S(14));
        if (res.pick >= 0)
            send(OV_CMD_OPTSET, res.pick, r.key);
        else if (res.step != 0 && r.count > 0)
            send(OV_CMD_OPTSET, stepChoice(r, res.step), r.key);
        else if (res.step != 0)
            send(OV_CMD_OPTSTEP, res.step, r.key);
    }
    profileSection(rightW - S(14));
    ImGui::EndChild();
}

/* ---- SETTINGS > BUTTONS: one device's binds ---------------------------------------------- */

constexpr int kButtonsCat = OV_SET_CATS;   /* after the option pages */
constexpr int kCreditsCat = OV_SET_CATS + 1;
int gResetAsk = -1;                        /* RESET TO DEFAULTS' popup */
int gLayoutAt[PORT_MPOV_CHOICES];          /* the layout row's choices -> layout indices */
char gLayoutName[40];

/* LABEL ............ KEY, A / Enter / a click: the next press binds it */
void bindRow(int i, float width)
{
    ImDrawList *dl = ImGui::GetWindowDrawList();
    const float h = S(38);
    const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + width, a.y + h);
    const bool waiting = gModel.bindCapRow == i;
    ImGui::PushID(i);
    if (ImGui::InvisibleButton("bind", ImVec2(width, h), ImGuiButtonFlags_EnableNav) && !waiting)
    {
        send(OV_CMD_BIND_ARM, i);
        gModel.bindCapRow = i;   /* shown at once; the capture arms on the next tick */
    }
    const bool lit = ImGui::IsItemHovered() || ImGui::IsItemFocused() || waiting;
    if (ImGui::IsItemFocused() && !waiting && gModel.bindCapRow < 0
        && (ImGui::IsKeyPressed(ImGuiKey_GamepadFaceLeft, false) || ImGui::IsKeyPressed(ImGuiKey_Delete, false)
            || ImGui::IsKeyPressed(ImGuiKey_Backspace, false)))
    {
        send(OV_CMD_BIND_CLEAR, i);
    }
    if (lit)
    {
        dl->AddRectFilled(a, b, alpha(STAMP, waiting ? 0.16f : 0.08f));
        dl->AddRectFilled(a, ImVec2(a.x + S(4), b.y), STAMP);
    }
    const char *lab = gModel.binds[i].label;
    const ImVec2 ls = fontUi->CalcTextSizeA(S(21), FLT_MAX, 0, lab);
    dl->AddText(fontUi, S(21), ImVec2(a.x + S(14), a.y + (h - ls.y) * 0.5f), INK, lab);
    const bool blink = fmod(ImGui::GetTime(), 0.9) < 0.6;
    const char *value = waiting ? (gModel.bindDev == 0 ? "PRESS A KEY..." : "PRESS A BUTTON...") : gModel.binds[i].value;
    const bool unbound = !waiting && (strcmp(value, "unbound") == 0 || strcmp(value, "N/A") == 0);
    const ImVec2 vs = fontType->CalcTextSizeA(S(20), FLT_MAX, 0, value);
    dl->AddText(fontType, S(20), ImVec2(b.x - S(14) - vs.x, a.y + (h - vs.y) * 0.5f),
                waiting ? (blink ? STAMP : alpha(STAMP, 0.35f)) : unbound ? INK_DIM : INK, value);
    ImGui::PopID();
    dl->AddLine(ImVec2(a.x, b.y), b, alpha(INK, 0.10f), S(1));
}

void buttonsPage(ImVec2 at, float w, float h)
{
    ImDrawList *dl = ImGui::GetWindowDrawList();
    const bool waiting = gModel.bindCount > 0 && gModel.bindCapRow >= 0;
    const float footH = S(44);
    ImGui::SetCursorScreenPos(at);
    ImGui::BeginChild("buttons", ImVec2(w, h - footH), ImGuiChildFlags_NavFlattened, ImGuiWindowFlags_NoBackground);
    const float rw = w - S(14);
    section("BUTTONS");
    ImGui::BeginDisabled(waiting);

    {   /* the device being bound */
        static PortMpOvRow r;
        memset(&r, 0, sizeof(r));
        snprintf(r.key, sizeof(r.key), "%s", "bind_dev");
        snprintf(r.label, sizeof(r.label), "%s", "DEVICE");
        snprintf(r.value, sizeof(r.value), "%s", gModel.devNames[gModel.bindDev]);
        r.count = gModel.devCount < PORT_MPOV_CHOICES ? gModel.devCount : PORT_MPOV_CHOICES;
        r.cur = gModel.bindDev;
        for (int k = 0; k < r.count; k++)
            snprintf(r.choice[k], sizeof(r.choice[k]), "%s", gModel.devNames[k]);
        const RowResult res = choiceRow(r, r.count > 1, rw);
        const int to = res.pick >= 0 ? res.pick : res.step != 0 ? stepChoice(r, res.step) : -1;
        if (to >= 0 && to != gModel.bindDev)
            send(OV_CMD_BIND_DEV, to);
    }
    if (gModel.bindCanMode)
    {   /* a pad: the port's own controls, or Rare's N64 control styles */
        static PortMpOvRow r;
        memset(&r, 0, sizeof(r));
        snprintf(r.key, sizeof(r.key), "%s", "bind_mode");
        snprintf(r.label, sizeof(r.label), "%s", "CONTROLS");
        snprintf(r.choice[0], sizeof(r.choice[0]), "%s", "MODERN");
        snprintf(r.choice[1], sizeof(r.choice[1]), "%s", "N64 CONTROL STYLES");
        r.count = 2;
        r.cur = gModel.bindN64 ? 1 : 0;
        snprintf(r.value, sizeof(r.value), "%s", r.choice[r.cur]);
        const RowResult res = choiceRow(r, true, rw);
        if ((res.pick >= 0 && res.pick != r.cur) || res.step != 0)
            send(OV_CMD_BIND_MODE);
    }
    if (gModel.bindDev > 0 && gModel.layoutCount > 0)
    {   /* a pad: a whole layout at once (the ones written for it, and the player's own) */
        static PortMpOvRow r;
        memset(&r, 0, sizeof(r));
        snprintf(r.key, sizeof(r.key), "%s", "bind_layout");
        snprintf(r.label, sizeof(r.label), "%s", "LAYOUT");
        r.cur = -1;
        for (int k = 0; k < gModel.layoutCount && r.count < PORT_MPOV_CHOICES; k++)
        {
            if (!gModel.layouts[k].fits && !gModel.layouts[k].user && k != gModel.layoutInUse)
                continue;
            if (k == gModel.layoutInUse)
                r.cur = r.count;
            gLayoutAt[r.count] = k;
            snprintf(r.choice[r.count], sizeof(r.choice[0]), "%s%s", gModel.layouts[k].name, gModel.layouts[k].user ? " (SAVED)" : "");
            r.count++;
        }
        snprintf(r.value, sizeof(r.value), "%s", r.cur >= 0 ? r.choice[r.cur] : "CUSTOM");
        if (r.count > 0)
        {
            const RowResult res = choiceRow(r, true, rw);
            const int to = res.pick >= 0 ? res.pick : res.step != 0 ? stepChoice(r, res.step) : -1;
            if (to >= 0 && to != r.cur)
                send(OV_CMD_LAYOUT_APPLY, gLayoutAt[to]);
        }
    }
    ImGui::EndDisabled();

    ImGui::Dummy(ImVec2(0, S(8)));
    for (int i = 0; i < gModel.bindCount; i++)
    {
        ImGui::BeginDisabled(waiting && gModel.bindCapRow != i);
        bindRow(i, rw);
        ImGui::EndDisabled();
    }

    ImGui::Dummy(ImVec2(0, S(14)));
    ImGui::BeginDisabled(waiting);
    if (gModel.bindDev > 0)
    {
        section("SAVE AS A LAYOUT");
        ImGui::PushFont(fontType, S(22));
        ImGui::SetNextItemWidth(rw - S(140));
        const bool enter = ImGui::InputTextWithHint("##layoutname", "MY LAYOUT", gLayoutName, sizeof(gLayoutName), ImGuiInputTextFlags_EnterReturnsTrue)
                        || oskField("LAYOUT NAME", gLayoutName, sizeof(gLayoutName));
        ImGui::PopFont();
        ImGui::SameLine();
        if ((plainButton("SAVE", gLayoutName[0] != '\0') || enter) && gLayoutName[0] != '\0')
        {
            send(OV_CMD_LAYOUT_SAVE, 0, gLayoutName);
            gLayoutName[0] = '\0';
        }
        const int in = gModel.layoutInUse;
        if (in >= 0 && gModel.layouts[in].user)
        {
            char lab[64];
            snprintf(lab, sizeof(lab), "DELETE \"%s\"", gModel.layouts[in].name);
            if (plainButton(lab))
                send(OV_CMD_LAYOUT_DELETE, in);
        }
    }
    ImGui::Dummy(ImVec2(0, S(6)));
    if (plainButton("RESET TO DEFAULTS") && gResetAsk < 0)
    {
        PopupDesc d;
        d.title = "RESET THE BUTTONS?";
        d.text = gModel.bindDev == 0 ? "Every key and mouse button goes back to its default."
                                     : "Every button of this controller goes back to its default.";
        d.buttons[0].label = "RESET";
        d.buttons[0].primary = true;
        d.buttons[1].label = "KEEP";
        d.buttonCount = 2;
        d.cancelButton = 1;
        gResetAsk = popup(d);
    }
    ImGui::EndDisabled();
    if (gResetAsk >= 0)
    {
        const int a = result(gResetAsk);
        if (a == 0)
            send(OV_CMD_BIND_RESET);
        if (a != -1)
            gResetAsk = -1;
    }
    ImGui::EndChild();

    /* the footer: what the buttons do here, in the device's glyphs */
    const float gh = S(24);
    ImVec2 p(at.x, at.y + h - footH + S(12));
    if (waiting)
    {
        const char *how = gModel.bindDev == 0 ? "PRESS THE KEY OR MOUSE BUTTON TO USE.   ESC: CANCEL"
                                              : "PRESS THE BUTTON TO USE.   HOLD IT: CLEAR.   ESC: CANCEL";
        dl->AddText(fontUi, S(18), p, STAMP, how);
    }
    else if (padFamily() == PadFamily::Keyboard)
    {
        dl->AddText(fontUi, S(18), p, INK_DIM, "ENTER OR CLICK: REBIND   DELETE: CLEAR");
    }
    else
    {
        p.x += prompt(dl, p, ImGuiKey_GamepadFaceDown, "REBIND", gh) + S(22);
        prompt(dl, p, ImGuiKey_GamepadFaceLeft, "CLEAR", gh);
    }
}

/* ---- SETTINGS > CREDITS: the port's people (the Options folder's CREDITS sheet, as it was) -- */

extern "C" const char *portBuildString(void);    /* the build's stamp */
extern "C" const char *portPlatformName(void);
extern "C" const char *portVersionLabel(void);   /* "v1.2.0" or "DEV <build>" */

void creditsPage(ImVec2 at, float w, float h)
{
    static const char *const lines[] = {
        "James Bond has returned August 17th 2026.",
        "",
        "A port based on the GoldenEye 007 decompilation by kholdfuzion.",
        "With contributions by Luchador, Trevor, AXDOOMER and many others.",
        "",
        "Developed by Murk17 and AXDOOMER.",
        "",
        "Project Midas logos and additional textures by Redvox57.",
        "",
        "Alpha tested by AdzyIn3D, Al, ben_GEDepot, EternallyAries, Graslu00, Paracusia, Raf, Redvox57, Scott, "
        "TH126, ShootersForever and ZKA.",
    };
    ImGui::SetCursorScreenPos(at);
    ImGui::BeginChild("credits", ImVec2(w, h), ImGuiChildFlags_NavFlattened, ImGuiWindowFlags_NoBackground);
    heading("GOLDENEYEMP");
    {
        char built[128];
        snprintf(built, sizeof(built), "%s  -  BUILD %s (%s)", portVersionLabel(), portBuildString(), portPlatformName());
        label(built);
    }
    ImGui::Dummy(ImVec2(0, S(14)));
    ImGui::PushTextWrapPos(0.0f);   /* the child's own width */
    ImGui::PushFont(fontType, S(20));
    for (const char *l : lines)
    {
        if (l[0] == '\0')
            ImGui::Dummy(ImVec2(0, S(10)));
        else
            ImGui::TextWrapped("%s", l);
    }
    ImGui::PopFont();
    ImGui::PopTextWrapPos();
    ImGui::EndChild();
}

/* ---- SETTINGS > UPDATES: this copy's version, the newest release, the install --------------- */

constexpr int kUpdatesCat = 6;   /* ovSetCategory's "UPDATES"; its one option row is the channel */
bool gUpdModal;                  /* the install's dossier card is up */
int gUpdShownState = -1;         /* the card's stage... */
double gUpdStageAt;              /* ...and when it began: the typed lines start over */

/* the card's typed lines, one after another while a stage lasts */
const char *const kUpdDownLines[] = {
    "Fetching MI5 servers...",
    "Establishing a secure line to Q Branch...",
    "Routing through the Severnaya relay...",
    "Slipping past the Janus firewall...",
    "Receiving the encrypted dossier...",
    "Checking the line for taps...",
};
const char *const kUpdVerifyLines[] = {
    "Checking Q Branch's seal (SHA-256)...",
    "Comparing fingerprints with GitHub's records...",
};
const char *const kUpdExtractLines[] = {
    "Decrypting the dossier...",
    "Unpacking field equipment...",
    "Shredding the envelope...",
};
const char *const kUpdReadyLines[] = { "Orders received. Awaiting your word, 007." };
const char *const kUpdRestartLines[] = { "Redeploying agent...", "Back in the field shortly." };
const char *const kUpdFailLines[] = { "The transmission was compromised." };
const char *const kUpdIdleLines[] = { "Line closed. Standing by." };

bool updBusy(int st)
{
    return st == PORT_UPD_DOWNLOADING || st == PORT_UPD_VERIFYING || st == PORT_UPD_EXTRACTING;
}

void megabytes(char *buf, size_t cap, long long done, long long size)
{
    if (size > 0)
        snprintf(buf, cap, "%.1f / %.1f MB   %d%%", done / 1048576.0, size / 1048576.0, (int) (done * 100 / size));
    else
        snprintf(buf, cap, "%.1f MB", done / 1048576.0);
}

/* typed text at a size and colour, wrapped to the cursor's column */
void typedWrap(const char *text, float size, ImU32 col)
{
    ImGui::PushTextWrapPos(0.0f);
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(col));
    ImGui::PushFont(fontType, S(size));
    ImGui::TextWrapped("%s", text);
    ImGui::PopFont();
    ImGui::PopStyleColor();
    ImGui::PopTextWrapPos();
}

void updatesHeader(const PortUpdateInfo &u)
{
    label("THIS COPY");
    ImGui::PushFont(fontType, S(34));
    ImGui::TextUnformatted(u.current);
    ImGui::PopFont();
    label(u.state == PORT_UPD_UNSUPPORTED ? "UPDATES ARE OFF IN THIS COPY"
          : u.dev ? "A DEV BUILD: RELEASES SHOW HERE, THE GAME NEVER ANNOUNCES THEM"
                  : "MI6 IS ASKED FOR NEW ORDERS EACH TIME THE GAME STARTS");
    ImGui::Dummy(ImVec2(0, S(8)));
}

void updatesBody(const PortUpdateInfo &u)
{
    section("LATEST ORDERS");
    char line[256];
    const int st = u.state;
    if (st == PORT_UPD_UNSUPPORTED)
    {
        typedWrap("The game updates itself on Windows. Here, download the new release from GitHub "
                  "(github.com/InfinityMP/GoldeneyeMP/releases).", 20, INK);
        return;
    }
    if (st == PORT_UPD_IDLE || st == PORT_UPD_CHECKING)
    {
        const int dots = (int) (ImGui::GetTime() * 3.0) % 4;
        snprintf(line, sizeof(line), "Contacting MI6%.*s", dots, "...");
        typedWrap(line, 22, INK);
        return;
    }
    if (st == PORT_UPD_CHECK_FAILED)
    {
        typedWrap(u.error, 20, STAMP);
    }
    else if (u.latest[0] == '\0')
    {
        typedWrap(u.alpha ? "No release yet, alpha or stable." : "No stable release yet. The Alpha channel may have one.", 20, INK);
    }
    else if (st == PORT_UPD_UPTODATE)
    {
        snprintf(line, sizeof(line), "%s is the newest %s release: this copy is up to date.", u.latest, u.alpha ? "alpha" : "stable");
        typedWrap(line, 20, INK);
    }
    else
    {
        ImGui::PushFont(fontUi, S(28));
        ImGui::TextUnformatted(u.latest);
        ImGui::PopFont();
        ImGui::SameLine(0, S(14));
        snprintf(line, sizeof(line), "%s%s%s", u.latestRc ? "ALPHA" : "STABLE", u.published[0] ? "  -  RELEASED " : "", u.published);
        ImGui::AlignTextToFramePadding();
        label(line);
        if (u.notes[0] != '\0')
        {
            ImGui::BeginChild("notes", ImVec2(0, S(110)), ImGuiChildFlags_Borders, ImGuiWindowFlags_None);
            typedWrap(u.notes, 18, INK);
            ImGui::EndChild();
        }
        ImGui::Dummy(ImVec2(0, S(8)));
        if (st == PORT_UPD_AVAILABLE || st == PORT_UPD_FAILED)
        {
            if (st == PORT_UPD_FAILED)
                typedWrap(u.error, 18, STAMP);
            char btn[64];
            snprintf(btn, sizeof(btn), st == PORT_UPD_FAILED ? "TRY AGAIN" : u.dev ? "INSTALL %s" : "INSTALL UPDATE", u.latest);
            if (stampButton(btn))
            {
                portUpdateInstall();
                gUpdModal = true;
            }
        }
        else if (updBusy(st))
        {
            if (st == PORT_UPD_DOWNLOADING)
                megabytes(line, sizeof(line), u.done, u.size);
            else
                snprintf(line, sizeof(line), st == PORT_UPD_VERIFYING ? "CHECKING THE SEAL..." : "UNPACKING...");
            label(line);
            if (plainButton("SHOW PROGRESS"))
                gUpdModal = true;
        }
        else if (st == PORT_UPD_READY || st == PORT_UPD_RESTARTING)
        {
            if (stampButton("RESTART TO INSTALL", st == PORT_UPD_READY))
                gUpdModal = true;
        }
    }
    ImGui::Dummy(ImVec2(0, S(6)));
    if (plainButton("CHECK AGAIN", st == PORT_UPD_UPTODATE || st == PORT_UPD_AVAILABLE || st == PORT_UPD_CHECK_FAILED || st == PORT_UPD_FAILED))
        portUpdateCheck();
}

/* the install as an MI6 file card: a headline per stage, typed lines, a
 * redaction-bar progress, and what to do next */
void updatesModal(const PortUpdateInfo &u)
{
    static const char *const kId = "##orders";
    if (!gUpdModal)
        return;
    if (!ImGui::IsPopupOpen(kId))
        ImGui::OpenPopup(kId);
    const int st = u.state;
    if (st != gUpdShownState)
    {
        gUpdShownState = st;
        gUpdStageAt = ImGui::GetTime();
    }
    const ImVec2 disp = ImGui::GetIO().DisplaySize;
    const ImVec2 size(S(860), S(500));
    ImGui::SetNextWindowPos(ImVec2(disp.x * 0.5f, disp.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(size);
    ImGui::PushStyleColor(ImGuiCol_PopupBg, ImGui::ColorConvertU32ToFloat4(PAPER_LT));
    ImGui::PushStyleColor(ImGuiCol_Border, ImGui::ColorConvertU32ToFloat4(PAPER_EDGE));
    ImGui::PushStyleColor(ImGuiCol_ModalWindowDimBg, ImVec4(0.02f, 0.02f, 0.02f, 0.62f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(40), S(30)));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, S(2));
    const bool open = ImGui::BeginPopupModal(kId, nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove
                                                                | ImGuiWindowFlags_NoSavedSettings);
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(3);
    if (!open)
        return;

    ImDrawList *dl = ImGui::GetWindowDrawList();
    const ImVec2 wp = ImGui::GetWindowPos();
    const float padX = S(40);
    const double now = ImGui::GetTime();

    /* the file's top line, and the stamp */
    dl->AddRectFilled(wp, ImVec2(wp.x + size.x, wp.y + S(6)), STAMP);
    dl->AddText(fontUi, S(16), ImVec2(wp.x + padX, wp.y + S(22)), GOLD, "SECRET INTELLIGENCE SERVICE  //  Q BRANCH");
    {
        const char *ref = "FILE GE-007/UPD";
        const ImVec2 rs = fontType->CalcTextSizeA(S(16), FLT_MAX, 0, ref);
        dl->AddText(fontType, S(16), ImVec2(wp.x + size.x - padX - rs.x, wp.y + S(22)), INK_DIM, ref);
        const char *stamp = st == PORT_UPD_FAILED ? "COMPROMISED" : st == PORT_UPD_READY || st == PORT_UPD_RESTARTING ? "APPROVED" : "EYES ONLY";
        const ImVec2 ss = fontUi->CalcTextSizeA(S(30), FLT_MAX, 0, stamp);
        const ImVec2 c(wp.x + size.x - padX - ss.x * 0.5f - S(14), wp.y + S(92));
        rotatedRect(dl, c, ImVec2(ss.x * 0.5f + S(14), ss.y * 0.5f + S(6)), -0.10f, alpha(STAMP, 0.85f), S(3));
        rotatedRect(dl, c, ImVec2(ss.x * 0.5f + S(9), ss.y * 0.5f + S(2)), -0.10f, alpha(STAMP, 0.55f), S(1.5f));
        dl->AddText(fontUi, S(30), ImVec2(c.x - ss.x * 0.5f, c.y - ss.y * 0.5f), alpha(STAMP, 0.85f), stamp);
    }

    /* the headline, and what is being installed */
    const char *head = st == PORT_UPD_DOWNLOADING ? "INTERCEPTING TRANSMISSION"
                     : st == PORT_UPD_VERIFYING   ? "CHECKING THE SEAL"
                     : st == PORT_UPD_EXTRACTING  ? "DECRYPTING DOSSIER"
                     : st == PORT_UPD_READY       ? "ORDERS RECEIVED"
                     : st == PORT_UPD_RESTARTING  ? "REDEPLOYING AGENT"
                     : st == PORT_UPD_FAILED      ? "MISSION FAILED"
                                                  : "TRANSMISSION CLOSED";
    ImGui::SetCursorPos(ImVec2(padX, S(58)));
    ImGui::PushFont(fontUi, S(40));
    ImGui::TextUnformatted(head);
    ImGui::PopFont();
    {
        char what[96];
        snprintf(what, sizeof(what), "GOLDENEYEMP %s  >>  %s", u.current, u.latest[0] ? u.latest : "?");
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(INK_DIM));
        ImGui::PushFont(fontType, S(19));
        ImGui::TextUnformatted(what);
        ImGui::PopFont();
        ImGui::PopStyleColor();
    }
    ImGui::Dummy(ImVec2(0, S(18)));

    /* the typed line: a new one every few seconds, letter by letter */
    {
        const char *const *lines = kUpdIdleLines;
        int n = 1;
        switch (st)
        {
            case PORT_UPD_DOWNLOADING: lines = kUpdDownLines; n = IM_ARRAYSIZE(kUpdDownLines); break;
            case PORT_UPD_VERIFYING: lines = kUpdVerifyLines; n = IM_ARRAYSIZE(kUpdVerifyLines); break;
            case PORT_UPD_EXTRACTING: lines = kUpdExtractLines; n = IM_ARRAYSIZE(kUpdExtractLines); break;
            case PORT_UPD_READY: lines = kUpdReadyLines; n = 1; break;
            case PORT_UPD_RESTARTING: lines = kUpdRestartLines; n = IM_ARRAYSIZE(kUpdRestartLines); break;
            case PORT_UPD_FAILED: lines = kUpdFailLines; n = 1; break;
            default: break;
        }
        const double per = 2.8;
        const double since = now - gUpdStageAt;
        const int k = (int) (since / per);
        const int idx = (n > 1) ? k % n : 0;
        const double lineAge = (n > 1) ? since - k * per : since;
        const char *l = lines[idx];
        const int len = (int) strlen(l);
        const int shown = ImMin(len, (int) (lineAge * 40.0));
        char buf[128];
        snprintf(buf, sizeof(buf), "> %.*s%s", shown, l, fmod(now, 0.8) < 0.45 ? "_" : " ");
        ImGui::PushFont(fontType, S(24));
        ImGui::TextUnformatted(buf);
        ImGui::PopFont();
    }
    ImGui::Dummy(ImVec2(0, S(14)));

    /* the progress: redaction bars filling in */
    if (updBusy(st) || st == PORT_UPD_READY || st == PORT_UPD_RESTARTING)
    {
        const int cells = 36;
        float frac = 1.0f;
        if (st == PORT_UPD_DOWNLOADING)
            frac = u.size > 0 ? (float) ((double) u.done / (double) u.size) : 0.0f;
        else if (st == PORT_UPD_EXTRACTING)
            frac = u.size > 0 ? (float) ((double) u.done / (double) u.size) : 0.0f;
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const float barW = size.x - padX * 2, cw = barW / cells, ch = S(22);
        const int full = (int) (frac * cells);
        for (int i = 0; i < cells; i++)
        {
            const ImVec2 a(at.x + i * cw + S(1.5f), at.y), b(at.x + (i + 1) * cw - S(1.5f), at.y + ch);
            if (i < full || (st == PORT_UPD_VERIFYING && fmod(now * 4.0 + i * 0.15, 2.0) < 1.0))
                dl->AddRectFilled(a, b, INK);
            else if (i == full && updBusy(st))
                dl->AddRectFilled(a, b, fmod(now, 0.5) < 0.25 ? STAMP : alpha(STAMP, 0.25f));
            else
                dl->AddRect(a, b, alpha(INK, 0.25f), 0, 0, S(1));
        }
        ImGui::Dummy(ImVec2(barW, ch + S(6)));
        char line[96];
        if (st == PORT_UPD_DOWNLOADING)
            megabytes(line, sizeof(line), u.done, u.size);
        else if (st == PORT_UPD_EXTRACTING)
            snprintf(line, sizeof(line), "FILE %lld / %lld", u.done, u.size);
        else if (st == PORT_UPD_VERIFYING)
            snprintf(line, sizeof(line), "SHA-256");
        else
            snprintf(line, sizeof(line), "VERIFIED  -  SHA-256 MATCHES GITHUB'S");
        label(line);
    }
    ImGui::Dummy(ImVec2(0, S(10)));
    if (st == PORT_UPD_READY)
        typedWrap(gModel.canAbort ? "Finish or abort the mission first: the game closes to install."
                                  : "The game closes, swaps its files and starts again by itself. "
                                    "Settings, saves and profiles stay as they are.",
                  18, gModel.canAbort ? STAMP : INK);
    else if (st == PORT_UPD_FAILED)
        typedWrap(u.error, 19, STAMP);

    /* what next */
    ImGui::SetCursorPos(ImVec2(padX, size.y - S(86)));
    bool close = false;
    const bool back = ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false);
    if (updBusy(st))
    {
        if (plainButton("ABORT"))
            portUpdateCancel();
        ImGui::SameLine(0, S(16));
        if (plainButton("KEEP GOING IN THE BACKGROUND") || back)
            close = true;
        ImGui::SetItemDefaultFocus();
    }
    else if (st == PORT_UPD_READY)
    {
        if (stampButton("RESTART NOW", !gModel.canAbort))
            send(OV_CMD_UPDATE_RESTART);
        ImGui::SetItemDefaultFocus();
        ImGui::SameLine(0, S(16));
        if (plainButton("LATER") || back)
            close = true;
    }
    else if (st != PORT_UPD_RESTARTING)
    {
        if (plainButton("CLOSE") || back)
            close = true;
        ImGui::SetItemDefaultFocus();
    }
    if (close)
    {
        if (back)
            gBackUsedFrame = ImGui::GetFrameCount();
        gUpdModal = false;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

/* ---- SETTINGS ------------------------------------------------------------------------------ */

void settingsTab(ImVec2 at, float w, float h)
{
    ImDrawList *dl = ImGui::GetWindowDrawList();
    constexpr int kSetPages = OV_SET_CATS + 2;   /* the option pages, then BUTTONS and CREDITS */
    if (gModel.bindCount > 0 && gModel.bindCapRow >= 0)
        gSetCat = kButtonsCat;   /* a row waits for a press: stay on it */

    /* the pages: LT / RT, Z / C, or a click */
    if (!ImGui::IsAnyItemActive() && !capturing() && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId))
    {
        if (ImGui::IsKeyPressed(ImGuiKey_GamepadL2, false) || ImGui::IsKeyPressed(ImGuiKey_Z, false))
            gSetCat = (gSetCat + kSetPages - 1) % kSetPages;
        else if (ImGui::IsKeyPressed(ImGuiKey_GamepadR2, false) || ImGui::IsKeyPressed(ImGuiKey_C, false))
            gSetCat = (gSetCat + 1) % kSetPages;
    }
    const float listW = S(230);
    const float glyphH = S(24);
    prompt(dl, at, ImGuiKey_GamepadL2, nullptr, glyphH);
    prompt(dl, ImVec2(at.x + listW - S(60), at.y), ImGuiKey_GamepadR2, nullptr, glyphH);
    ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + glyphH + S(12)));
    ImGui::BeginGroup();
    for (int c = 0; c < kSetPages; c++)
    {
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const char *name = c == kButtonsCat ? "BUTTONS" : c == kCreditsCat ? "CREDITS" : ovSetCategory[c];
        ImGui::PushID(c);
        if (ImGui::InvisibleButton("cat", ImVec2(listW, S(46))))
        {
            gSetCat = c;
        }
        const bool hov = ImGui::IsItemHovered();
        ImGui::PopID();
        const bool on = c == gSetCat;
        if (on)
        {
            dl->AddRectFilled(p, ImVec2(p.x + listW, p.y + S(46)), alpha(INK, 0.08f));
            dl->AddRectFilled(p, ImVec2(p.x + S(5), p.y + S(46)), STAMP);
        }
        dl->AddText(fontUi, S(23), ImVec2(p.x + S(18), p.y + S(11)), on ? INK : hov ? INK : INK_DIM, name);
    }
    ImGui::EndGroup();
    /* leaving the mission, or the game: under the pages, asked first */
    if (gModel.canAbort)
    {
        static int abortAsk = -1;
        ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + h - S(96)));
        const bool online = gModel.onlineMatch != 0;
        if (plainButton(online ? "LEAVE MATCH" : "ABORT MISSION") && abortAsk < 0)
        {
            PopupDesc d;
            d.title = online ? "LEAVE THE MATCH?" : "ABORT MISSION?";
            d.text = online ? "The match ends for everyone. All agents go back to the room, which stays open."
                            : "Back to the menus. This mission's progress is lost.";
            d.buttons[0].label = online ? "LEAVE" : "ABORT";
            d.buttons[0].primary = true;
            d.buttons[1].label = "CANCEL";
            d.buttonCount = 2;
            d.cancelButton = 1;
            abortAsk = popup(d);
        }
        if (abortAsk >= 0)
        {
            const int a = result(abortAsk);
            if (a == 0)
                send(OV_CMD_ABORT);
            if (a != -1)
                abortAsk = -1;
        }
    }
    ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + h - S(48)));
    if (plainButton("QUIT GAME") && gQuitAsk < 0)
    {
        PopupDesc d;
        d.title = "QUIT GOLDENEYE?";
        d.text = "The game closes. Your settings are already saved.";
        d.buttons[0].label = "QUIT";
        d.buttons[0].primary = true;
        d.buttons[1].label = "STAY";
        d.buttonCount = 2;
        d.cancelButton = 1;
        gQuitAsk = popup(d);
    }
    if (gQuitAsk >= 0)
    {
        const int a = result(gQuitAsk);
        if (a == 0)
            send(OV_CMD_QUIT);
        if (a != -1)
            gQuitAsk = -1;
    }

    {   /* a mode picked in exclusive fullscreen: keep it, or it goes back by itself */
        static int ask = -1;
        if (gModel.resAsk && ask < 0)
        {
            PopupDesc d;
            d.title = "KEEP THIS RESOLUTION?";
            d.text = "If the picture is wrong, wait: it goes back by itself in a few seconds.";
            d.buttons[0].label = "KEEP";
            d.buttons[0].primary = true;
            d.buttons[1].label = "GO BACK";
            d.buttonCount = 2;
            d.cancelButton = 1;
            ask = popup(d);
        }
        else if (ask >= 0)
        {
            const int a = result(ask);
            if (a == 0 || a == 1 || a == -2)
            {
                send(OV_CMD_RES_KEEP, a == 0 ? 1 : 0);
                gModel.resAsk = 0;
                ask = -1;
            }
            else if (!gModel.resAsk)
            {
                dismiss(ask);   /* it went back by itself */
                result(ask);
                ask = -1;
            }
        }
    }
    const float rightX = at.x + listW + S(40);
    const float rightW = at.x + w - rightX;
    const float helpH = S(80);
    dl->AddLine(ImVec2(rightX - S(20), at.y), ImVec2(rightX - S(20), at.y + h), IM_COL32(38, 32, 22, 50), S(2));
    if (gSetCat == kButtonsCat)
    {
        buttonsPage(ImVec2(rightX, at.y), rightW, h);
        return;
    }
    if (gSetCat == kCreditsCat)
    {
        creditsPage(ImVec2(rightX, at.y), rightW, h);
        return;
    }
    ImGui::SetCursorScreenPos(ImVec2(rightX, at.y));
    static int helpRow = -1;
    int nowHelp = -1;
    ImGui::BeginChild("settings", ImVec2(rightW, h - helpH), ImGuiChildFlags_NavFlattened, ImGuiWindowFlags_NoBackground);
    section(ovSetCategory[gSetCat]);
    PortUpdateInfo upd;
    if (gSetCat == kUpdatesCat)
    {
        portUpdateGet(&upd);
        updatesHeader(upd);
    }
    bool anyRow = false;
    static int shownCat = -1, shownVersion;
    /* on a page change, or the first rows of a fresh opening; the mouse does not need it */
    const bool focusFirst = (shownCat != gSetCat || (shownVersion == 0 && gModel.version != 0)) && padFamily() != PadFamily::Keyboard;
    shownCat = gSetCat;
    shownVersion = gModel.version;
    for (int i = 0; i < gModel.setCount; i++)
    {
        const PortMpOvRow &r = gModel.set[i];
        if (r.section != gSetCat)
        {
            continue;
        }
        if (!anyRow && focusFirst)
            ImGui::SetKeyboardFocusHere();   /* a page opened: the pad starts on its first row */
        const RowResult res = choiceRow(r, true, rightW - S(14));
        anyRow = true;
        if (res.focused)
            nowHelp = i;
        if (res.pick >= 0)
            send(OV_CMD_OPTSET, r.values[res.pick], r.key);   /* an option's index; the resolution's list entry */
        else if (res.step != 0 && r.count > 0)
            send(OV_CMD_OPTSET, r.values[stepChoice(r, res.step)], r.key);
        else if (res.step != 0)
            send(OV_CMD_OPTSTEP, res.step, r.key);
    }
    if (gSetCat == kUpdatesCat)
        updatesBody(upd);
    ImGui::EndChild();
    if (gSetCat == kUpdatesCat)
        updatesModal(upd);
    if (nowHelp >= 0)
    {
        helpRow = nowHelp;
    }
    if (helpRow >= 0 && helpRow < gModel.setCount && gModel.set[helpRow].section == gSetCat && gModel.help[helpRow][0] != '\0')
    {
        ImGui::SetCursorScreenPos(ImVec2(rightX, at.y + h - helpH + S(10)));
        ImGui::PushTextWrapPos(rightX + rightW);
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(INK_DIM));
        ImGui::PushFont(fontType, S(18));
        ImGui::TextWrapped("%s", gModel.help[helpRow]);
        ImGui::PopFont();
        ImGui::PopStyleColor();
        ImGui::PopTextWrapPos();
    }
}

} /* namespace */

extern "C" void ovUiOpened(int tab, int page)
{
    if (tab >= 0 && tab < PORT_OVERLAY_TAB_COUNT)
    {
        gTab = tab == PORT_OVERLAY_TAB_GAME ? PORT_OVERLAY_TAB_ONLINE : tab;   /* the match is on ONLINE */
    }
    gPicking = page == PORT_OVERLAY_PAGE_CHARS;
    if (page == PORT_OVERLAY_PAGE_OSK) oskOpenNext();
    gPickerFocus = gPicking;
    {   /* tests: GE_OVERLAY=wset opens the custom weapon set's page */
        const char *e = getenv("GE_OVERLAY");
        if (e != nullptr && e[0] == 'w' && tab == PORT_OVERLAY_TAB_GAME) gWsetEdit = true;
        if (e != nullptr && e[0] == 'g' && e[1] == 'a' && e[2] == 'r' && tab == PORT_OVERLAY_TAB_GAME) { gArenaPick = true; gArenaFocus = true; }   /* "garena" */
        if (e != nullptr && e[0] == 'g' && e[1] == 'm' && tab == PORT_OVERLAY_TAB_GAME) gMatchesUp = true;   /* "gmatches" */
        if (e != nullptr && e[0] == 's' && e[1] == 'b' && tab == PORT_OVERLAY_TAB_SETTINGS) gSetCat = kButtonsCat;   /* "sbuttons" */
        if (e != nullptr && e[0] == 's' && e[1] == 'g' && tab == PORT_OVERLAY_TAB_SETTINGS) gSetCat = 4;             /* "sgameplay" */
        if (e != nullptr && e[0] == 's' && e[1] == 'u' && tab == PORT_OVERLAY_TAB_SETTINGS) { gSetCat = kUpdatesCat; gUpdModal = e[2] == 'm'; }   /* "supdates", "sumodal" */
        if (e != nullptr && e[0] == 's' && e[1] >= '0' && e[1] <= '7' && tab == PORT_OVERLAY_TAB_SETTINGS) gSetCat = e[1] - '0';   /* "s1": GRAPHICS */
    }
    if (page >= 0 && page < PORT_OVERLAY_PAGE_CHARS)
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

    ovModelGet(&gModel, &gModelVersion);
    uploadPhotos();

    if (gAsked && (s.inLobby || s.netState != PORTNET_CONNECTING))
    {
        gAsked = s.netState == PORTNET_CONNECTING;
    }

    ImGui::GetBackgroundDrawList()->AddRectFilled(ImVec2(0, 0), disp, SHADE);

    const ImVec2 size(S(1360) < disp.x - S(24) ? S(1360) : disp.x - S(24), S(860) < disp.y - S(16) ? S(860) : disp.y - S(16));
    const ImVec2 pos((disp.x - size.x) * 0.5f, (disp.y - size.y) * 0.5f);
    ImGui::SetNextWindowPos(pos);
    ImGui::SetNextWindowSize(size);
    ImGui::Begin("##dossier", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings
                 | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollWithMouse);
    ImDrawList *dl = ImGui::GetWindowDrawList();

    /* the folder: a tab on top, the cover, the sheet clipped inside */
    const float tabH = S(48);
    const ImVec2 body(pos.x, pos.y + tabH);
    const ImVec2 end(pos.x + size.x, pos.y + size.y);
    dl->AddRectFilled(ImVec2(body.x + S(12), body.y + S(14)), ImVec2(end.x + S(12), end.y + S(14)), IM_COL32(0, 0, 0, 110));
    folderTab(dl, ImVec2(pos.x + S(40), pos.y), S(260), tabH + S(2), "FILE 007-MP");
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
    {
        /* on the folder's cover, under the sheet's foot: never over a row */
        /* the room's footer runs long ([LT][RT] COLUMNS): the stamp steps left of it (last frame's say) */
        const ImVec2 c(sheet.x + (sheetEnd.x - sheet.x) * (gLobbyCols ? 0.36f : 0.5f), end.y - S(28));
        const ImU32 col = IM_COL32(176, 30, 30, 70);
        stampText(dl, fontUi, S(26), c, col, -0.10f, "FOR YOUR EYES ONLY");
        rotatedRect(dl, c, ImVec2(S(150), S(24)), -0.10f, col, S(3));
    }

    /* the tab strip, LB / RB */
    const float pad = S(36);
    ImGui::SetCursorScreenPos(ImVec2(sheet.x + S(110), sheet.y + S(10)));
    /* SETTINGS alone, unless in internet play (MULTIPLAYER > INTERNET, or a room) */
    /* the match's options (GAME) live on ONLINE, beside the room's roster */
    static const int kInternetTabs[] = { PORT_OVERLAY_TAB_SETTINGS, PORT_OVERLAY_TAB_ONLINE, PORT_OVERLAY_TAB_PLAYER };
    static const int kBaseTabs[] = { PORT_OVERLAY_TAB_SETTINGS };
    const int *const ids = s.internet ? kInternetTabs : kBaseTabs;
    const int tabCount = s.internet ? 3 : 1;
    const char *labels[PORT_OVERLAY_TAB_COUNT];
    int tabAt = -1;
    for (int i = 0; i < tabCount; i++)
    {
        labels[i] = kTabs[ids[i]];
        if (ids[i] == gTab) tabAt = i;
    }
    if (tabAt < 0)
    {
        tabAt = 0;   /* SETTINGS */
        gTab = ids[tabAt];
        gPicking = false;
    }
    const bool tabChanged = tabStrip(labels, tabCount, &tabAt, sheetEnd.x - sheet.x - S(110) - pad);
    gTab = ids[tabAt];
    if (tabChanged)
    {
        gPicking = false;
        if (gTab == PORT_OVERLAY_TAB_ONLINE)
        {
            gWantRefresh = true;
        }
    }

    const ImVec2 at(sheet.x + pad, ImGui::GetCursorScreenPos().y + S(6));
    const float w = sheetEnd.x - pad - at.x;
    const float h = sheetEnd.y - S(24) - at.y;
    ImGui::PushID(gTab);
    gLobbyCols = false;
    switch (gTab)
    {
        case PORT_OVERLAY_TAB_GAME: gameTab(s, at, w, h); break;
        case PORT_OVERLAY_TAB_PLAYER: playerTab(s, at, w, h); break;
        case PORT_OVERLAY_TAB_SETTINGS: settingsTab(at, w, h); break;
        default: connectionTab(s, at, w, h); break;
    }
    ImGui::PopID();

    /* the folder's foot: what the network last said, and the buttons */
    {
        const float y = end.y - S(44);
        char line[OV_TEXT_MAX + 8];
        snprintf(line, sizeof(line), "> %s", s.status[0] != '\0' ? s.status : "standing by");
        dl->AddText(fontType, S(19), ImVec2(sheet.x, y + S(4)), INK, line);
        const float gh = S(28);
        float x = sheetEnd.x;
        struct { ImGuiKey k; const char *t; } p[] = {
            { ImGuiKey_GamepadFaceDown, "SELECT" },
            { ImGuiKey_GamepadFaceRight, (gPicking || gArenaPick || gWsetEdit || gMatchesUp) ? "BACK" : "CLOSE" },
            { ImGuiKey_GamepadL1, "TABS" },
        };
        const int prompts = s.internet ? 3 : 2;   /* one tab: nothing to switch to */
        /* right to left: measure, then draw */
        for (int i = prompts - 1; i >= 0; i--)
        {
            const float pw = prompt(ImGui::GetForegroundDrawList(), ImVec2(-10000, -10000), p[i].k, p[i].t, gh);
            x -= pw + S(26);
            prompt(dl, ImVec2(x, y), p[i].k, p[i].t, gh);
        }
        if (gLobbyCols)
        {   /* the room's columns: [LT][RT] COLUMNS */
            const float rw = prompt(ImGui::GetForegroundDrawList(), ImVec2(-10000, -10000), ImGuiKey_GamepadR2, "COLUMNS", gh);
            x -= rw + S(26);
            prompt(dl, ImVec2(x, y), ImGuiKey_GamepadR2, "COLUMNS", gh);
            const float lw = prompt(ImGui::GetForegroundDrawList(), ImVec2(-10000, -10000), ImGuiKey_GamepadL2, nullptr, gh);
            x -= lw + S(6);
            prompt(dl, ImVec2(x, y), ImGuiKey_GamepadL2, nullptr, gh);
        }

    }
    /* pads: down past a column's last row goes on to the next column's first (and up back) */
    ImGui::NavMoveRequestTryWrapping(ImGui::GetCurrentWindow(), ImGuiNavMoveFlags_WrapY);
    ImGui::End();

    /* back / leave: Esc or the pad's B, with nothing being typed and no popup up */
    if (!ImGui::IsAnyItemActive() && !capturing() && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId)
        && gBackUsedFrame != ImGui::GetFrameCount()
        && (ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false)))
    {
        if (gPicking)
            gPicking = false;
        else if (gArenaPick)
            gArenaPick = false;
        else if (gWsetEdit || gMatchesUp)
            gWsetEdit = gMatchesUp = false;
        else
            *keepOpen = 0;   /* in internet play: back to MULTIPLAYER's LOCAL / INTERNET, under it */
    }

    oskDraw();   /* over everything, when a field opened it */
}
