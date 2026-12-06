/**
 * ov_kit.h - the overlay's building blocks, drawn by the render thread in the
 * overlay's look (overlay_theme.h), usable whether the full overlay is up or not:
 *
 *   toasts    short notices stacked in a corner; one may carry a hold ring
 *             ("hold Y to accept"): the action fires once the key or pad button
 *             is held for its time. Shown with the overlay closed too, and they
 *             take no input then (only the hold is watched).
 *   popups    a modal card: title, text, an optional image, buttons; any size,
 *             centred or anchored. Takes input while it is up.
 *   sidebar   a panel that slides in from a side with a list of choices.
 *             Takes input while it is up.
 *   tabs      the LB / RB tab strip and the button prompts.
 *
 * Toasts, popups and sidebars can be asked for from any thread (the C API in
 * port_overlay.h goes through here); answers come back by id.
 */
#ifndef OV_KIT_H
#define OV_KIT_H

#include "imgui.h"

namespace ov {

enum Corner { TOP_RIGHT, TOP_LEFT, BOTTOM_RIGHT, BOTTOM_LEFT, TOP_CENTRE, BOTTOM_CENTRE };

/* a key or pad button the player holds (hold rings) or presses (prompts) */
struct Press
{
    ImGuiKey key = ImGuiKey_None;   /* keyboard, or ImGuiKey_Gamepad* for a pad button */
    ImGuiKey pad = ImGuiKey_None;   /* the pad's equivalent, either works */
};

struct ToastDesc
{
    const char *title = nullptr;    /* small caps line on top; may be null */
    const char *text = "";
    Corner corner = TOP_RIGHT;
    float seconds = 4.0f;           /* on screen; a hold toast stays until it fires or times out */
    ImU32 accent = 0;               /* the stripe; 0 = the theme's gold */
    ImTextureID image = 0;          /* a small picture on the left; 0 = none */
    ImVec2 imageSize = ImVec2(0, 0);
    /* a hold ring: hold `hold` for `holdSeconds` and the toast answers 1 */
    Press hold;
    float holdSeconds = 0.0f;       /* 0 = no ring */
    const char *holdLabel = nullptr;   /* "ACCEPT" */
    /* a shortcut drawn before the text, in the device's glyphs: the pad's
     * buttons pressed together, or `key` on the keyboard */
    ImGuiKey shortcutPad[3] = {};
    int shortcutPadCount = 0;
    ImGuiKey shortcutKey = ImGuiKey_None;
};

struct PopupButton
{
    const char *label;
    bool primary = false;           /* the red stamp: the page's main action */
};

struct PopupDesc
{
    const char *title = "";
    const char *text = "";
    ImTextureID image = 0;
    ImVec2 imageSize = ImVec2(0, 0);
    PopupButton buttons[4] = {};
    int buttonCount = 0;
    ImVec2 size = ImVec2(0, 0);     /* px at 1080p; 0 = fits the content */
    ImVec2 anchor = ImVec2(0.5f, 0.5f);   /* where on the screen (0..1), its centre */
    int cancelButton = -1;          /* the button B / Esc answers; -1 = they do nothing */
};

struct SidebarItem
{
    const char *label;
    const char *hint = nullptr;     /* a second, smaller line */
    bool enabled = true;
};

struct SidebarDesc
{
    const char *title = "";
    SidebarItem items[16] = {};
    int itemCount = 0;
    bool right = true;              /* which side it slides from */
    float width = 420.0f;           /* px at 1080p */
};

/* any thread. Each returns an id; answers come back through result() */
int toast(const ToastDesc &d);
int popup(const PopupDesc &d);
int sidebar(const SidebarDesc &d);
void dismiss(int id);

/* any thread: -1 = no answer yet (or unknown id); a popup's button index; a
 * sidebar's item index; 1 for a toast's hold; -2 = closed without an answer.
 * Reading an answer forgets it. */
int result(int id);

/* any thread: popups or a sidebar are up or asked for (input goes to them) */
bool capturing();
/* any thread: anything at all to draw (a toast too) */
bool anyVisible();
/* main thread's view, any thread: the key or pad button is held now (hold rings) */
bool held(ImGuiKey k);

/* render thread, once per frame: draw toasts, popups and the sidebar over
 * whatever else was drawn. Inside the overlay's ImGui frame. */
void drawLayers(bool overlayOpen);

/* a colour at a fraction of its alpha */
ImU32 alpha(ImU32 c, float a);

/* ---- drawing helpers for pages -------------------------------------------------------- */

/* a button prompt: the pad glyph (A, B, X, Y, LB, RB, START...) as a badge,
 * then its label; returns the width used */
/* colours: 0 = the dossier's ink on paper (over the game: light glyphs, light words) */
float prompt(ImDrawList *dl, ImVec2 pos, ImGuiKey pad, const char *label, float height,
             ImU32 fill = 0, ImU32 ink = 0, ImU32 text = 0);

/* the tab strip: LB [ TAB  TAB  TAB ] RB; *current changes with LB / RB, a
 * click, or Ctrl+Tab. Draws at the cursor across `width`; returns true when it
 * changed */
bool tabStrip(const char *const *labels, int count, int *current, float width);

} /* namespace ov */

#endif
