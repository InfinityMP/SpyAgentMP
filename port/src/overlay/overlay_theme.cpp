/**
 * overlay_theme.cpp - see overlay_theme.h.
 *
 * Fonts come from the system (none are shipped): Bahnschrift (Windows 10+)
 * for labels, Courier New Bold for the typewritten parts; DejaVu on Linux;
 * ImGui's own font when neither is there.
 */
#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "overlay_theme.h"

extern "C" void portConLogf(const char *fmt, ...);   /* port_console.c */

namespace ov {

ImFont *fontUi;
ImFont *fontType;
static float sScale = 1.0f;

float S(float px)
{
    return px * sScale;
}

void stampText(ImDrawList *dl, ImFont *font, float size, ImVec2 centre, ImU32 col, float radians, const char *text)
{
    const ImVec2 ts = font->CalcTextSizeA(size, FLT_MAX, 0.0f, text);
    const int first = dl->VtxBuffer.Size;
    dl->AddText(font, size, ImVec2(centre.x - ts.x * 0.5f, centre.y - ts.y * 0.5f), col, text);
    const float c = cosf(radians), s = sinf(radians);
    for (int i = first; i < dl->VtxBuffer.Size; i++)
    {
        ImDrawVert &v = dl->VtxBuffer[i];
        const float x = v.pos.x - centre.x, y = v.pos.y - centre.y;
        v.pos = ImVec2(centre.x + x * c - y * s, centre.y + x * s + y * c);
    }
}

void crosshair(ImDrawList *dl, ImVec2 p, float r, ImU32 col)
{
    const float t = r * 0.16f;
    dl->AddCircle(p, r, col, 24, t);
    dl->AddLine(ImVec2(p.x - r * 1.45f, p.y), ImVec2(p.x - r * 0.35f, p.y), col, t);
    dl->AddLine(ImVec2(p.x + r * 0.35f, p.y), ImVec2(p.x + r * 1.45f, p.y), col, t);
    dl->AddLine(ImVec2(p.x, p.y - r * 1.45f), ImVec2(p.x, p.y - r * 0.35f), col, t);
    dl->AddLine(ImVec2(p.x, p.y + r * 0.35f), ImVec2(p.x, p.y + r * 1.45f), col, t);
}

void paperClip(ImDrawList *dl, ImVec2 p, float h)
{
    const ImU32 metal = IM_COL32(150, 150, 146, 255);
    const float w = h * 0.30f, t = h * 0.045f;
    dl->AddRect(p, ImVec2(p.x + w, p.y + h), metal, w * 0.5f, 0, t);
    dl->AddRect(ImVec2(p.x + w * 0.2f, p.y + h * 0.12f), ImVec2(p.x + w * 0.8f, p.y + h * 0.78f), metal, w * 0.3f, 0, t);
}

} /* namespace ov */

using namespace ov;

float ovThemeScaleFor(float w, float h)
{
    /* designed at 1920 x 1080; the panel keeps its proportions */
    float s = h / 1080.0f;
    if (w / 1920.0f < s) s = w / 1920.0f;
    if (s < 0.5f) s = 0.5f;
    if (s > 3.0f) s = 3.0f;
    return (float) (int) (s * 20.0f + 0.5f) / 20.0f;   /* steps of 5 %, so a drag-resize doesn't rebuild every frame */
}

static ImVec4 c4(ImU32 c, float a = -1.0f)
{
    ImVec4 v = ImGui::ColorConvertU32ToFloat4(c);
    if (a >= 0.0f) v.w = a;
    return v;
}

void ovThemeApply(float scale)
{
    sScale = scale;
    ImGuiStyle st;
    ImGui::StyleColorsLight(&st);

    st.WindowPadding = ImVec2(0, 0);
    st.FramePadding = ImVec2(10, 6);
    st.ItemSpacing = ImVec2(12, 10);
    st.ItemInnerSpacing = ImVec2(8, 6);
    st.CellPadding = ImVec2(10, 6);
    st.ScrollbarSize = 14;
    st.GrabMinSize = 12;
    st.WindowBorderSize = 0;
    st.ChildBorderSize = 1;
    st.FrameBorderSize = 1;
    st.PopupBorderSize = 1;
    st.WindowRounding = st.ChildRounding = st.FrameRounding = st.PopupRounding = 0;
    st.ScrollbarRounding = st.GrabRounding = st.TabRounding = 0;
    st.SelectableTextAlign = ImVec2(0.0f, 0.5f);

    ImVec4 *c = st.Colors;
    c[ImGuiCol_Text]                 = c4(INK);
    c[ImGuiCol_TextDisabled]         = c4(INK_DIM, 0.75f);
    c[ImGuiCol_WindowBg]             = c4(0, 0.0f);
    c[ImGuiCol_ChildBg]              = c4(INK, 0.035f);
    c[ImGuiCol_PopupBg]              = c4(PAPER_LT);
    c[ImGuiCol_Border]               = c4(INK, 0.40f);
    c[ImGuiCol_BorderShadow]         = c4(0, 0.0f);
    c[ImGuiCol_FrameBg]              = c4(IM_COL32(232, 222, 184, 255));
    c[ImGuiCol_FrameBgHovered]       = c4(IM_COL32(238, 230, 198, 255));
    c[ImGuiCol_FrameBgActive]        = c4(IM_COL32(244, 238, 212, 255));
    c[ImGuiCol_Button]               = c4(INK, 0.06f);
    c[ImGuiCol_ButtonHovered]        = c4(INK, 0.16f);
    c[ImGuiCol_ButtonActive]         = c4(INK, 0.28f);
    c[ImGuiCol_Header]               = c4(INK, 0.10f);
    c[ImGuiCol_HeaderHovered]        = c4(INK, 0.16f);
    c[ImGuiCol_HeaderActive]         = c4(INK, 0.24f);
    c[ImGuiCol_CheckMark]            = c4(STAMP);
    c[ImGuiCol_SliderGrab]           = c4(INK_DIM);
    c[ImGuiCol_SliderGrabActive]     = c4(INK);
    c[ImGuiCol_Separator]            = c4(INK, 0.35f);
    c[ImGuiCol_SeparatorHovered]     = c4(INK, 0.50f);
    c[ImGuiCol_SeparatorActive]      = c4(INK, 0.70f);
    c[ImGuiCol_ScrollbarBg]          = c4(INK, 0.05f);
    c[ImGuiCol_ScrollbarGrab]        = c4(INK, 0.30f);
    c[ImGuiCol_ScrollbarGrabHovered] = c4(INK, 0.45f);
    c[ImGuiCol_ScrollbarGrabActive]  = c4(INK, 0.60f);
    c[ImGuiCol_TableHeaderBg]        = c4(INK, 0.08f);
    c[ImGuiCol_TableBorderStrong]    = c4(INK, 0.45f);
    c[ImGuiCol_TableBorderLight]     = c4(INK, 0.18f);
    c[ImGuiCol_TableRowBg]           = c4(0, 0.0f);
    c[ImGuiCol_TableRowBgAlt]        = c4(INK, 0.035f);
    c[ImGuiCol_TextSelectedBg]       = c4(STAMP, 0.25f);
    c[ImGuiCol_NavCursor]            = c4(STAMP);
    c[ImGuiCol_ModalWindowDimBg]     = c4(0, 0.35f);

    st.ScaleAllSizes(scale);
    st.FontSizeBase = 22.0f * scale;
    ImGui::GetStyle() = st;
}

static ImFont *tryFont(const char *const *paths, int count)
{
    ImGuiIO &io = ImGui::GetIO();
    for (int i = 0; i < count; i++)
    {
        FILE *f = fopen(paths[i], "rb");
        if (f == NULL)
        {
            continue;
        }
        fclose(f);
        ImFont *font = io.Fonts->AddFontFromFileTTF(paths[i], 22.0f);
        if (font != NULL)
        {
            portConLogf("ge: overlay: font %s\n", paths[i]);
            return font;
        }
    }
    return NULL;
}

void ovThemeLoadFonts(void)
{
    char ui[3][300], type[2][300];
    const char *uiP[5], *typeP[4];
    int nu = 0, nt = 0;
#ifdef _WIN32
    const char *win = getenv("WINDIR");
    if (win == NULL) win = "C:\\Windows";
    snprintf(ui[0], sizeof(ui[0]), "%s\\Fonts\\bahnschrift.ttf", win);
    snprintf(ui[1], sizeof(ui[1]), "%s\\Fonts\\segoeui.ttf", win);
    snprintf(ui[2], sizeof(ui[2]), "%s\\Fonts\\arial.ttf", win);
    snprintf(type[0], sizeof(type[0]), "%s\\Fonts\\courbd.ttf", win);
    snprintf(type[1], sizeof(type[1]), "%s\\Fonts\\cour.ttf", win);
    uiP[nu++] = ui[0]; uiP[nu++] = ui[1]; uiP[nu++] = ui[2];
    typeP[nt++] = type[0]; typeP[nt++] = type[1];
#else
    (void) ui; (void) type;
    uiP[nu++] = "/usr/share/fonts/truetype/dejavu/DejaVuSansCondensed-Bold.ttf";
    uiP[nu++] = "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf";
    typeP[nt++] = "/usr/share/fonts/truetype/dejavu/DejaVuSansMono-Bold.ttf";
    typeP[nt++] = "/usr/share/fonts/truetype/liberation/LiberationMono-Bold.ttf";
#endif
    fontUi = tryFont(uiP, nu);
    if (fontUi == NULL)
    {
        fontUi = ImGui::GetIO().Fonts->AddFontDefault();
    }
    fontType = tryFont(typeP, nt);
    if (fontType == NULL)
    {
        fontType = fontUi;
    }
    ImGui::GetIO().FontDefault = fontUi;
}
