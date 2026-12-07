/**
 * overlay.cpp - the overlay's plumbing (see port_overlay.h): open/close, the
 * main thread's input handed to ImGui on the render thread, the ImGui frame
 * itself, and neutral game input while it is open. The pages are in
 * overlay_ui.cpp.
 *
 * Input: SDL events arrive on the main thread, but ImGui lives on the render
 * thread (it owns GL). Events are queued under a mutex and replayed into
 * ImGui's io at the start of each overlay frame. Controller events are only
 * observed (the game's own pad code still needs them for hotplug); keyboard,
 * mouse and text events are eaten while the overlay is open.
 */
#include <SDL.h>
#include <float.h>
#include <string.h>
#include "../../fast3d/glad/glad.h"   /* the renderer's GL loader: the framebuffer binding */
#include "imgui.h"
#include "backends/imgui_impl_opengl3.h"
#include "port_overlay.h"
#include "ov_bridge.h"
#include "ov_kit.h"
#include "ov_pads.h"
#include "ov_chat.h"
#include "imgui_internal.h"   /* the nav window, for right-stick scrolling */
#include "overlay_theme.h"

extern "C" void portConLogf(const char *fmt, ...);   /* port_console.c */
extern "C" int portInputOverlayPadChord(void);         /* input_pc.c: overlay_pad */
extern "C" int portBindCaptureActive(void);            /* port_watchpages.c: a row waits for a press */
extern "C" int portConIsOpen(void);                  /* the tilde console holds text input too */
extern "C" int portTextInputActive(void);            /* video.c: the game's name entry, likewise */

namespace {

enum OvEvKind { EV_KEY, EV_CHAR, EV_MOUSE_POS, EV_MOUSE_BUTTON, EV_WHEEL, EV_PAD_BUTTON, EV_PAD_AXIS, EV_FOCUS };

struct OvEv
{
    OvEvKind kind;
    int a, b;           /* key: ImGuiKey, down | button: index, down | pos: x, y | axis: ImGuiKey, value */
    float fx, fy;
    unsigned int ch;
};

const int kQueueMax = 512;

SDL_mutex *gLock;
OvEv gQueue[kQueueMax];
int gQueueLen;
SDL_atomic_t gOpen;            /* the overlay is up */
SDL_atomic_t gWantTab = { -1 };
SDL_atomic_t gWantPage;
int gGate;                     /* sim thread: blocking until the buttons are let go */

/* controller open combo: BACK + START, or GUIDE */
bool gPadBack, gPadStart, gPadL3, gPadR3;
bool sKbUsed;   /* the keyboard or mouse has been used: a pad plugged in later waits for its first press */
SDL_atomic_t gRightY;   /* the right stick's Y, x 1000, the strongest pad's: scrolls the pane in focus */

/* the device in use: the glyphs follow the last one that did something */
void noteDevice(const SDL_Event *ev)
{
    static int forced = -1;   /* GE_OVERLAY_PAD=xbox|ps5|switch|...: the glyphs of one family (screenshots) */
    if (forced < 0)
    {
        const char *e = SDL_getenv("GE_OVERLAY_PAD");
        forced = 0;
        for (int f = 0; e != nullptr && f < (int) ov::PadFamily::Count; f++)
        {
            char name[24];
            SDL_snprintf(name, sizeof(name), "%s", ov::padFamilyName((ov::PadFamily) f));
            for (char *q = name; *q; q++) *q = (char) SDL_tolower(*q);
            if (SDL_strncasecmp(e, name, SDL_strlen(e)) == 0)
            {
                const bool sw = f >= (int) ov::PadFamily::SwitchPro && f <= (int) ov::PadFamily::JoyConPair;
                ov::setPadDevice((ov::PadFamily) f, sw ? ov::FaceLayout::EastAccepts : ov::FaceLayout::SouthAccepts);
                forced = 1;
                break;
            }
        }
    }
    if (forced)
    {
        return;
    }    switch (ev->type)
    {
        case SDL_KEYDOWN:
        case SDL_MOUSEBUTTONDOWN:
        case SDL_MOUSEWHEEL:
            sKbUsed = true;
            ov::setPadDevice(ov::PadFamily::Keyboard, ov::FaceLayout::SouthAccepts);
            break;
        case SDL_CONTROLLERDEVICEADDED:
            if (!sKbUsed)
            {   /* a pad there from the start, nothing typed yet: its glyphs (the F1 hint too) */
                const ov::PadFamily f = ov::padFamilyFromSdl2Type((int) SDL_GameControllerTypeForIndex(ev->cdevice.which));
                const bool nintendo = f == ov::PadFamily::SwitchPro || f == ov::PadFamily::JoyConLeft
                                   || f == ov::PadFamily::JoyConRight || f == ov::PadFamily::JoyConPair;
                const bool byLabel = SDL_GetHintBoolean(SDL_HINT_GAMECONTROLLER_USE_BUTTON_LABELS, SDL_TRUE) != SDL_FALSE;
                ov::setPadDevice(f, nintendo && byLabel ? ov::FaceLayout::EastAccepts : ov::FaceLayout::SouthAccepts);
            }
            break;
        case SDL_CONTROLLERBUTTONDOWN:
        case SDL_CONTROLLERAXISMOTION:
        {
            const SDL_JoystickID id = ev->type == SDL_CONTROLLERBUTTONDOWN ? ev->cbutton.which : ev->caxis.which;
            if (ev->type == SDL_CONTROLLERAXISMOTION && (ev->caxis.value > -16000 && ev->caxis.value < 16000))
            {
                break;   /* a stick at rest, or drifting */
            }
            SDL_GameController *gc = SDL_GameControllerFromInstanceID(id);
            const ov::PadFamily f = ov::padFamilyFromSdl2Type(gc != nullptr ? (int) SDL_GameControllerGetType(gc) : 0);
            const bool nintendo = f == ov::PadFamily::SwitchPro || f == ov::PadFamily::JoyConLeft
                               || f == ov::PadFamily::JoyConRight || f == ov::PadFamily::JoyConPair;
            /* SDL reports a Nintendo pad by its labels unless told otherwise: its
             * "A" (the right button) arrives as SDL's A, which accepts */
            const bool byLabel = SDL_GetHintBoolean(SDL_HINT_GAMECONTROLLER_USE_BUTTON_LABELS, SDL_TRUE) != SDL_FALSE;
            ov::setPadDevice(f, nintendo && byLabel ? ov::FaceLayout::EastAccepts : ov::FaceLayout::SouthAccepts);
            break;
        }
        default:
            break;
    }
}

/* every key and pad button's held state, kept by the main thread whatever the
 * overlay does (ov::held: a toast's hold ring works with the overlay closed) */
SDL_atomic_t gHeld[ImGuiKey_NamedKey_END];

/* the left stick as a second d-pad: ImGui's gamepad navigation reads the d-pad
 * only. Each direction is pressed while the stick or the d-pad holds it. */
int gStickDir[4];   /* up, down, left, right: the stick (main thread) */
int gDpadDir[4];    /* the d-pad itself */
const ImGuiKey kDpadKeys[4] = { ImGuiKey_GamepadDpadUp, ImGuiKey_GamepadDpadDown, ImGuiKey_GamepadDpadLeft, ImGuiKey_GamepadDpadRight };

/* input goes to the overlay: the full overlay, or a popup / sidebar on its own */
bool capturingNow()
{
    return SDL_AtomicGet(&gOpen) != 0 || ov::capturing() || ov::chatTyping();
}

void lockQ() { if (!gLock) gLock = SDL_CreateMutex(); SDL_LockMutex(gLock); }
void unlockQ() { SDL_UnlockMutex(gLock); }

void push(const OvEv &e)
{
    lockQ();
    if (gQueueLen < kQueueMax)
    {
        gQueue[gQueueLen++] = e;
    }
    unlockQ();
}

ImGuiKey keyFromSdl(SDL_Keycode k)
{
    switch (k)
    {
        case SDLK_TAB: return ImGuiKey_Tab;
        case SDLK_LEFT: return ImGuiKey_LeftArrow;
        case SDLK_RIGHT: return ImGuiKey_RightArrow;
        case SDLK_UP: return ImGuiKey_UpArrow;
        case SDLK_DOWN: return ImGuiKey_DownArrow;
        case SDLK_PAGEUP: return ImGuiKey_PageUp;
        case SDLK_PAGEDOWN: return ImGuiKey_PageDown;
        case SDLK_HOME: return ImGuiKey_Home;
        case SDLK_END: return ImGuiKey_End;
        case SDLK_INSERT: return ImGuiKey_Insert;
        case SDLK_DELETE: return ImGuiKey_Delete;
        case SDLK_BACKSPACE: return ImGuiKey_Backspace;
        case SDLK_SPACE: return ImGuiKey_Space;
        case SDLK_RETURN: return ImGuiKey_Enter;
        case SDLK_KP_ENTER: return ImGuiKey_KeypadEnter;
        case SDLK_ESCAPE: return ImGuiKey_Escape;
        case SDLK_LCTRL: return ImGuiKey_LeftCtrl;
        case SDLK_RCTRL: return ImGuiKey_RightCtrl;
        case SDLK_LSHIFT: return ImGuiKey_LeftShift;
        case SDLK_RSHIFT: return ImGuiKey_RightShift;
        case SDLK_LALT: return ImGuiKey_LeftAlt;
        case SDLK_RALT: return ImGuiKey_RightAlt;
        default:
            if (k >= SDLK_a && k <= SDLK_z) return (ImGuiKey) (ImGuiKey_A + (k - SDLK_a));
            if (k >= SDLK_0 && k <= SDLK_9) return (ImGuiKey) (ImGuiKey_0 + (k - SDLK_0));
            if (k >= SDLK_F1 && k <= SDLK_F12) return (ImGuiKey) (ImGuiKey_F1 + (k - SDLK_F1));
            return ImGuiKey_None;
    }
}

void setHeld(ImGuiKey k, bool down)
{
    if (k > ImGuiKey_None && k < ImGuiKey_NamedKey_END)
    {
        SDL_AtomicSet(&gHeld[k], down ? 1 : 0);
    }
}

ImGuiKey padKey(int button)
{
    switch (button)
    {
        case SDL_CONTROLLER_BUTTON_A: return ImGuiKey_GamepadFaceDown;
        case SDL_CONTROLLER_BUTTON_B: return ImGuiKey_GamepadFaceRight;
        case SDL_CONTROLLER_BUTTON_X: return ImGuiKey_GamepadFaceLeft;
        case SDL_CONTROLLER_BUTTON_Y: return ImGuiKey_GamepadFaceUp;
        case SDL_CONTROLLER_BUTTON_DPAD_UP: return ImGuiKey_GamepadDpadUp;
        case SDL_CONTROLLER_BUTTON_DPAD_DOWN: return ImGuiKey_GamepadDpadDown;
        case SDL_CONTROLLER_BUTTON_DPAD_LEFT: return ImGuiKey_GamepadDpadLeft;
        case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: return ImGuiKey_GamepadDpadRight;
        case SDL_CONTROLLER_BUTTON_LEFTSHOULDER: return ImGuiKey_GamepadL1;
        case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: return ImGuiKey_GamepadR1;
        case SDL_CONTROLLER_BUTTON_START: return ImGuiKey_GamepadStart;
        case SDL_CONTROLLER_BUTTON_BACK: return ImGuiKey_GamepadBack;
        case SDL_CONTROLLER_BUTTON_LEFTSTICK: return ImGuiKey_GamepadL3;
        case SDL_CONTROLLER_BUTTON_RIGHTSTICK: return ImGuiKey_GamepadR3;
        default: return ImGuiKey_None;
    }
}

void setOpen(bool open)
{
    if (SDL_AtomicGet(&gOpen) == (open ? 1 : 0))
    {
        return;
    }
    SDL_AtomicSet(&gOpen, open ? 1 : 0);
    portConLogf("ge: overlay: %s\n", open ? "open" : "closed");
}

/* main thread: the SDL text session the overlay holds */
bool gTextOn;

void syncTextInput(bool want)
{
    if (want && !SDL_IsTextInputActive())
    {
        SDL_StartTextInput();
        gTextOn = true;
    }
    else if (!want && gTextOn)
    {
        gTextOn = false;
        if (!portConIsOpen() && !portTextInputActive())
        {
            SDL_StopTextInput();
        }
    }
}

/* render thread */
bool gImInit;
float gScale;

void replayInput(ImGuiIO &io)
{
    OvEv q[kQueueMax];
    int n;

    lockQ();
    n = gQueueLen;
    memcpy(q, gQueue, sizeof(OvEv) * (size_t) n);
    gQueueLen = 0;
    unlockQ();

    for (int i = 0; i < n; i++)
    {
        const OvEv &e = q[i];
        switch (e.kind)
        {
            case EV_KEY:
                io.AddKeyEvent((ImGuiKey) e.a, e.b != 0);
                break;
            case EV_CHAR:
                io.AddInputCharacter(e.ch);
                break;
            case EV_MOUSE_POS:
                io.AddMousePosEvent(e.fx, e.fy);
                break;
            case EV_MOUSE_BUTTON:
                io.AddMouseButtonEvent(e.a, e.b != 0);
                break;
            case EV_WHEEL:
                io.AddMouseWheelEvent(e.fx, e.fy);
                break;
            case EV_PAD_BUTTON:
                io.AddKeyEvent((ImGuiKey) e.a, e.b != 0);
                break;
            case EV_PAD_AXIS:
                io.AddKeyAnalogEvent((ImGuiKey) e.a, e.fx > 0.0f, e.fx);
                break;
            case EV_FOCUS:
                io.AddFocusEvent(e.a != 0);
                break;
        }
    }
}

void initImGui()
{
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = nullptr;            /* nothing to remember between runs */
    io.LogFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    io.BackendFlags |= ImGuiBackendFlags_HasGamepad;
    io.BackendPlatformName = "gemp_sdl2_queue";
    ImGui_ImplOpenGL3_Init(nullptr);
    ovThemeLoadFonts();
    gImInit = true;
    portConLogf("ge: overlay: Dear ImGui %s ready\n", IMGUI_VERSION);
}

} /* namespace */

bool ov::held(ImGuiKey k)
{
    return k > ImGuiKey_None && k < ImGuiKey_NamedKey_END && SDL_AtomicGet(&gHeld[k]) != 0;
}

/* ---- public --------------------------------------------------------------------------- */

static SDL_mutex *bridgeMutex()
{
    static SDL_mutex *m = SDL_CreateMutex();   /* C++ static init: made once, thread-safe */
    return m;
}

extern "C" void ovBridgeLock(void)
{
    SDL_LockMutex(bridgeMutex());
}

extern "C" void ovBridgeUnlock(void)
{
    SDL_UnlockMutex(bridgeMutex());
}

extern "C" int portOverlayIsOpen(void)
{
    return SDL_AtomicGet(&gOpen);
}

extern "C" void portOverlayOpen(int tab, int page)
{
    SDL_AtomicSet(&gWantPage, page);
    SDL_AtomicSet(&gWantTab, tab);
    setOpen(true);
}

extern "C" void portOverlayClose(void)
{
    setOpen(false);
}

extern "C" int portOverlayOnEvent(const void *sdlEvent)
{
    const SDL_Event *ev = (const SDL_Event *) sdlEvent;
    const bool open = SDL_AtomicGet(&gOpen) != 0;

    /* held state, for hold rings: every key and button, overlay open or not */
    if (ev->type == SDL_KEYDOWN || ev->type == SDL_KEYUP)
    {
        setHeld(keyFromSdl(ev->key.keysym.sym), ev->type == SDL_KEYDOWN);
    }
    else if (ev->type == SDL_CONTROLLERBUTTONDOWN || ev->type == SDL_CONTROLLERBUTTONUP)
    {
        setHeld(padKey(ev->cbutton.button), ev->type == SDL_CONTROLLERBUTTONDOWN);
    }

    noteDevice(ev);

    /* SETTINGS > BUTTONS is waiting for a press: the capture reads the keyboard,
     * mouse and pads itself, so the overlay hears nothing until it is done (no
     * F1, no navigation). Esc gives up - on a pad's row too, which has no cancel
     * button of its own (every button can be bound). */
    if (open && portBindCaptureActive())
    {
        if (ev->type == SDL_KEYDOWN && ev->key.keysym.sym == SDLK_ESCAPE && !ev->key.repeat)
        {
            OvCmd c = {};
            c.type = OV_CMD_BIND_CANCEL;
            ovBridgePush(&c);
        }
        switch (ev->type)
        {
            case SDL_KEYDOWN: case SDL_KEYUP: case SDL_TEXTINPUT:
            case SDL_MOUSEBUTTONDOWN: case SDL_MOUSEBUTTONUP: case SDL_MOUSEWHEEL:
                return 1;
            case SDL_CONTROLLERBUTTONDOWN:
                if (ev->cbutton.button == SDL_CONTROLLER_BUTTON_BACK) gPadBack = true;
                if (ev->cbutton.button == SDL_CONTROLLER_BUTTON_START) gPadStart = true;
                if (ev->cbutton.button == SDL_CONTROLLER_BUTTON_LEFTSTICK) gPadL3 = true;
                if (ev->cbutton.button == SDL_CONTROLLER_BUTTON_RIGHTSTICK) gPadR3 = true;
                return 0;
            case SDL_CONTROLLERBUTTONUP:
                if (ev->cbutton.button == SDL_CONTROLLER_BUTTON_BACK) gPadBack = false;
                if (ev->cbutton.button == SDL_CONTROLLER_BUTTON_START) gPadStart = false;
                if (ev->cbutton.button == SDL_CONTROLLER_BUTTON_LEFTSTICK) gPadL3 = false;
                if (ev->cbutton.button == SDL_CONTROLLER_BUTTON_RIGHTSTICK) gPadR3 = false;
                return 0;
            case SDL_CONTROLLERAXISMOTION:
                return 0;
            default:
                break;   /* motion, focus: as usual */
        }
    }

    /* F1, GUIDE, and the pad shortcut chosen in Settings (overlay_pad): the overlay itself */
    bool toggle = false;
    if (ev->type == SDL_KEYDOWN && ev->key.keysym.sym == SDLK_F1 && !ev->key.repeat)
    {
        toggle = true;
    }
    if (ev->type == SDL_CONTROLLERBUTTONDOWN || ev->type == SDL_CONTROLLERBUTTONUP)
    {
        const bool down = ev->type == SDL_CONTROLLERBUTTONDOWN;
        const int b = ev->cbutton.button;
        if (b == SDL_CONTROLLER_BUTTON_BACK) gPadBack = down;
        if (b == SDL_CONTROLLER_BUTTON_START) gPadStart = down;
        if (b == SDL_CONTROLLER_BUTTON_LEFTSTICK) gPadL3 = down;
        if (b == SDL_CONTROLLER_BUTTON_RIGHTSTICK) gPadR3 = down;
        const int chord = portInputOverlayPadChord();
        const bool backStart = chord == 0 && (b == SDL_CONTROLLER_BUTTON_BACK || b == SDL_CONTROLLER_BUTTON_START) && gPadBack && gPadStart;
        const bool sticks = chord == 1 && (b == SDL_CONTROLLER_BUTTON_LEFTSTICK || b == SDL_CONTROLLER_BUTTON_RIGHTSTICK) && gPadL3 && gPadR3;
        if (down && (b == SDL_CONTROLLER_BUTTON_GUIDE || backStart || sticks))
        {
            toggle = true;
        }
    }
    /* T in a room, nothing else taking the keyboard: the chat line (ov_chat.h). Not
     * while the console or the game's own name entry has SDL's text input. */
    if (ev->type == SDL_KEYDOWN && ev->key.keysym.sym == SDLK_t && !ev->key.repeat && !open
        && !capturingNow() && !SDL_IsTextInputActive())
    {
        OvSnapshot s;
        ovBridgeGet(&s);
        if (s.inLobby)
        {
            ov::chatOpen();
            return 1;
        }
    }
    if (toggle && !ov::capturing())   /* a popup / sidebar answers first */
    {
        if (open) portOverlayClose(); else portOverlayOpen(-1, -1);
    }
    const bool capture = capturingNow();

    /* SDL sends SDL_TEXTINPUT only while text input is on: on while the overlay
     * takes input (so its fields can be typed in), back off afterwards unless
     * the console or the game's own name entry still wants it */
    syncTextInput(capture);

    switch (ev->type)
    {
        case SDL_KEYDOWN:
        case SDL_KEYUP:
        {
            if (ev->key.keysym.sym == SDLK_F1)
            {
                return 1;
            }
            if (!capture)
            {
                return 0;
            }
            const bool down = ev->type == SDL_KEYDOWN;
            OvEv e = {};
            e.kind = EV_KEY;
            /* modifiers as ImGui wants them, then the key itself */
            const SDL_Keymod m = (SDL_Keymod) ev->key.keysym.mod;
            e.a = ImGuiMod_Ctrl; e.b = (m & KMOD_CTRL) != 0; push(e);
            e.a = ImGuiMod_Shift; e.b = (m & KMOD_SHIFT) != 0; push(e);
            e.a = ImGuiMod_Alt; e.b = (m & KMOD_ALT) != 0; push(e);
            const ImGuiKey k = keyFromSdl(ev->key.keysym.sym);
            if (k != ImGuiKey_None)
            {
                e.a = k; e.b = down; push(e);
            }
            return 1;
        }
        case SDL_TEXTINPUT:
            if (!capture)
            {
                return 0;
            }
            {
                /* UTF-8 to code points */
                const unsigned char *s = (const unsigned char *) ev->text.text;
                while (*s)
                {
                    unsigned int c = *s++;
                    if (c >= 0xC0)
                    {
                        int extra = (c >= 0xF0) ? 3 : (c >= 0xE0) ? 2 : 1;
                        c &= (0x3F >> extra);
                        while (extra-- > 0 && (*s & 0xC0) == 0x80)
                        {
                            c = (c << 6) | (*s++ & 0x3F);
                        }
                    }
                    OvEv e = {};
                    e.kind = EV_CHAR;
                    e.ch = c;
                    push(e);
                }
            }
            return 1;
        case SDL_MOUSEMOTION:
            if (!capture) return 0;
            { OvEv e = {}; e.kind = EV_MOUSE_POS; e.fx = (float) ev->motion.x; e.fy = (float) ev->motion.y; push(e); }
            return 1;
        case SDL_MOUSEBUTTONDOWN:
        case SDL_MOUSEBUTTONUP:
            if (!capture) return 0;
            {
                const int b = ev->button.button == SDL_BUTTON_LEFT ? 0 : ev->button.button == SDL_BUTTON_RIGHT ? 1
                            : ev->button.button == SDL_BUTTON_MIDDLE ? 2 : -1;
                if (b >= 0)
                {
                    OvEv e = {}; e.kind = EV_MOUSE_POS; e.fx = (float) ev->button.x; e.fy = (float) ev->button.y; push(e);
                    e.kind = EV_MOUSE_BUTTON; e.a = b; e.b = ev->type == SDL_MOUSEBUTTONDOWN; push(e);
                }
            }
            return 1;
        case SDL_MOUSEWHEEL:
            if (!capture) return 0;
            { OvEv e = {}; e.kind = EV_WHEEL; e.fx = (float) ev->wheel.x; e.fy = (float) ev->wheel.y; push(e); }
            return 1;
        case SDL_CONTROLLERBUTTONDOWN:
        case SDL_CONTROLLERBUTTONUP:
            if (capture && !toggle)
            {
                const ImGuiKey k = padKey(ev->cbutton.button);
                int dir = -1;
                for (int d = 0; d < 4; d++) if (kDpadKeys[d] == k) dir = d;
                if (dir >= 0)
                {
                    gDpadDir[dir] = ev->type == SDL_CONTROLLERBUTTONDOWN;
                    OvEv e = {}; e.kind = EV_PAD_BUTTON; e.a = k; e.b = gDpadDir[dir] || gStickDir[dir]; push(e);
                }
                else if (k != ImGuiKey_None)
                {
                    OvEv e = {}; e.kind = EV_PAD_BUTTON; e.a = k; e.b = ev->type == SDL_CONTROLLERBUTTONDOWN; push(e);
                }
            }
            return 0;   /* observed, not eaten: the pad code tracks controllers through these */
        case SDL_CONTROLLERAXISMOTION:
            if (capture && ev->caxis.axis <= SDL_CONTROLLER_AXIS_LEFTY)
            {
                const float v = ev->caxis.value / 32767.0f;
                const float dz = 0.35f;
                OvEv e = {}; e.kind = EV_PAD_AXIS;
                if (ev->caxis.axis == SDL_CONTROLLER_AXIS_LEFTX)
                {
                    e.a = ImGuiKey_GamepadLStickLeft; e.fx = v < -dz ? -v : 0.0f; push(e);
                    e.a = ImGuiKey_GamepadLStickRight; e.fx = v > dz ? v : 0.0f; push(e);
                }
                else
                {
                    e.a = ImGuiKey_GamepadLStickUp; e.fx = v < -dz ? -v : 0.0f; push(e);
                    e.a = ImGuiKey_GamepadLStickDown; e.fx = v > dz ? v : 0.0f; push(e);
                }
                /* the stick as a d-pad, for navigation: in past half way, out under a third */
                const int neg = ev->caxis.axis == SDL_CONTROLLER_AXIS_LEFTX ? 2 : 0;   /* left / up */
                for (int side = 0; side < 2; side++)
                {
                    const int d = neg + side;
                    const float along = side == 0 ? -v : v;
                    const int now = gStickDir[d] ? along > 0.33f : along > 0.5f;
                    if (now != gStickDir[d])
                    {
                        gStickDir[d] = now;
                        OvEv b = {}; b.kind = EV_PAD_BUTTON; b.a = kDpadKeys[d]; b.b = gDpadDir[d] || gStickDir[d]; push(b);
                    }
                }
            }
            else if (capture && (ev->caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERLEFT || ev->caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERRIGHT))
            {   /* LT / RT are axes to SDL: a button past half way */
                const float v = ev->caxis.value / 32767.0f;
                OvEv e = {}; e.kind = EV_PAD_AXIS;
                e.a = ev->caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERLEFT ? ImGuiKey_GamepadL2 : ImGuiKey_GamepadR2;
                e.fx = v > 0.5f ? v : 0.0f;
                push(e);
            }
            else if (ev->caxis.axis == SDL_CONTROLLER_AXIS_RIGHTY)
            {
                SDL_AtomicSet(&gRightY, capture ? (int) (ev->caxis.value / 32.767f) : 0);
            }
            return 0;
        case SDL_WINDOWEVENT:
            if (ev->window.event == SDL_WINDOWEVENT_FOCUS_GAINED || ev->window.event == SDL_WINDOWEVENT_FOCUS_LOST)
            {
                OvEv e = {}; e.kind = EV_FOCUS; e.a = ev->window.event == SDL_WINDOWEVENT_FOCUS_GAINED; push(e);
                if (ev->window.event == SDL_WINDOWEVENT_FOCUS_LOST)
                {
                    for (int i = 0; i < ImGuiKey_NamedKey_END; i++) SDL_AtomicSet(&gHeld[i], 0);   /* no key-ups come */
                }
            }
            return 0;
        default:
            return 0;
    }
}

/* the right stick scrolls the pane in focus (or under the pointer), as
 * mkw-recomp's Ui::StickScroll: a dead zone of 0.2, the response squared above
 * it, faster the longer it is held */
static void rightStickScroll(float dt)
{
    static float held;
    const float v = (float) SDL_AtomicGet(&gRightY) / 1000.0f;
    if (v > -0.2f && v < 0.2f)
    {
        held = 0.0f;
        return;
    }
    held += dt;
    const float mag = (fabsf(v) - 0.2f) / 0.8f;
    const float boost = 1.0f + (held > 1.2f ? 1.2f : held);   /* up to 2.2x after 1.2 s */
    const float speed = ov::S(1600.0f) * mag * mag * boost * (v < 0 ? -1.0f : 1.0f);
    ImGuiContext &g = *GImGui;
    ImGuiWindow *w = g.NavWindow != nullptr ? g.NavWindow : g.HoveredWindow;
    while (w != nullptr && w->ScrollMax.y <= 0.0f && (w->Flags & ImGuiWindowFlags_ChildWindow))
    {
        w = w->ParentWindow;   /* a row's own window cannot scroll: its pane can */
    }
    if (w != nullptr && w->ScrollMax.y > 0.0f)
    {
        ImGui::SetScrollY(w, w->Scroll.y + speed * dt);
    }
}

/* the banner (portOverlaySetBanner): any thread writes it, the render reads it */
static SDL_SpinLock gBannerLock;
static char gBanner[128];

extern "C" void portOverlaySetBanner(const char *text)
{
    SDL_AtomicLock(&gBannerLock);
    snprintf(gBanner, sizeof(gBanner), "%s", (text != nullptr) ? text : "");
    SDL_AtomicUnlock(&gBannerLock);
}

/* across the top, centred: a strip of the dossier's paper */
static void bannerDraw()
{
    char text[sizeof(gBanner)];
    SDL_AtomicLock(&gBannerLock);
    memcpy(text, gBanner, sizeof(text));
    SDL_AtomicUnlock(&gBannerLock);
    if (text[0] == '\0')
    {
        return;
    }
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    const ImVec2 view = ImGui::GetIO().DisplaySize;
    const float fs = ov::S(26);
    const ImVec2 ts = ov::fontUi->CalcTextSizeA(fs, FLT_MAX, 0, text);
    const ImVec2 a(view.x * 0.5f - ts.x * 0.5f - ov::S(28), ov::S(40));
    const ImVec2 b(view.x * 0.5f + ts.x * 0.5f + ov::S(28), a.y + ts.y + ov::S(24));
    dl->AddRectFilled(ImVec2(a.x + ov::S(4), a.y + ov::S(5)), ImVec2(b.x + ov::S(4), b.y + ov::S(5)), ov::SHADE);
    dl->AddRectFilled(a, b, ov::PAPER_LT);
    dl->AddRectFilled(a, ImVec2(a.x + ov::S(6), b.y), ov::STAMP);
    dl->AddText(ov::fontUi, fs, ImVec2(a.x + ov::S(28), a.y + ov::S(12)), ov::INK, text);
}

extern "C" void portOverlayRender(void *window)
{
    static bool wasCapturing, wasOpen;
    const bool open = SDL_AtomicGet(&gOpen) != 0;
    const bool capture = capturingNow();

    if (!capture && wasCapturing)
    {
        lockQ(); gQueueLen = 0; unlockQ();   /* nothing typed while it is closed reaches the next opening */
        if (gImInit)
        {
            ImGui::GetIO().ClearInputKeys();
            ImGui::GetIO().ClearInputMouse();
        }
    }
    wasCapturing = capture;
    {   /* a bind capture started or ended: what ImGui thought was held (the A
         * that armed the row) never got its release, and the d-pad state is stale */
        static bool wasBinding;
        const bool binding = portBindCaptureActive() != 0;
        if (binding != wasBinding && gImInit)
        {
            ImGui::GetIO().ClearInputKeys();
            for (int d = 0; d < 4; d++) gStickDir[d] = gDpadDir[d] = 0;
        }
        wasBinding = binding;
    }
    if (!open)
    {
        wasOpen = false;
    }
    OvSnapshot snap;
    ovBridgeGet(&snap);
    bool banner;
    SDL_AtomicLock(&gBannerLock);
    banner = gBanner[0] != '\0';
    SDL_AtomicUnlock(&gBannerLock);
    if (!open && !banner && !ov::anyVisible() && !(gImInit && ov::chatVisible(snap)) && !ov::chatTyping()
        && !(snap.inLobby && !gImInit))
    {
        return;   /* nothing to draw: no ImGui frame at all */
    }
    if (!gImInit)
    {
        initImGui();
    }

    SDL_Window *wnd = (SDL_Window *) window;
    int ww = 0, wh = 0, dw = 0, dh = 0;
    SDL_GetWindowSize(wnd, &ww, &wh);
    SDL_GL_GetDrawableSize(wnd, &dw, &dh);
    if (ww <= 0 || wh <= 0)
    {
        return;
    }

    ImGuiIO &io = ImGui::GetIO();
    io.DisplaySize = ImVec2((float) ww, (float) wh);
    io.DisplayFramebufferScale = ImVec2((float) dw / (float) ww, (float) dh / (float) wh);
    {
        static Uint64 last;
        const Uint64 now = SDL_GetPerformanceCounter();
        io.DeltaTime = last ? (float) ((double) (now - last) / (double) SDL_GetPerformanceFrequency()) : 1.0f / 60.0f;
        if (io.DeltaTime <= 0.0f || io.DeltaTime > 0.5f) io.DeltaTime = 1.0f / 60.0f;
        last = now;
    }
    {
        const float scale = ovThemeScaleFor((float) ww, (float) wh);
        if (scale != gScale)
        {
            gScale = scale;
            ovThemeApply(scale);
        }
    }
    io.MouseDrawCursor = false;   /* GE's crosshair is drawn below */
    if (capture)
    {
        {   /* tests: GE_OVERLAY_NAV="ddrda..." presses the d-pad (u d l r), A (a), B (b),
         * LB / RB ([ ]), LT / RT (< >), one every 10 frames once the overlay is up */
        static const char *nav = SDL_getenv("GE_OVERLAY_NAV");
        static int frame;
        static ImGuiKey up = ImGuiKey_None;   /* the last press, let go first */
        if (nav != nullptr && *nav == '\0' && up != ImGuiKey_None && ++frame % 10 == 0)
        {   /* the script ran out: let go of its last press too */
            OvEv e = {}; e.kind = EV_PAD_BUTTON; e.a = up; e.b = 0; push(e);
            up = ImGuiKey_None;
        }
        if (nav != nullptr && *nav != '\0' && SDL_AtomicGet(&gOpen) && ++frame % 10 == 0)
        {
            ImGuiKey k = ImGuiKey_None;
            switch (*nav)
            {
                case 'u': k = ImGuiKey_GamepadDpadUp; break;
                case 'd': k = ImGuiKey_GamepadDpadDown; break;
                case 'l': k = ImGuiKey_GamepadDpadLeft; break;
                case 'r': k = ImGuiKey_GamepadDpadRight; break;
                case 'a': k = ImGuiKey_GamepadFaceDown; break;
                case 'b': k = ImGuiKey_GamepadFaceRight; break;
                case '[': k = ImGuiKey_GamepadL1; break;
                case ']': k = ImGuiKey_GamepadR1; break;
                case '<': k = ImGuiKey_GamepadL2; break;
                case '>': k = ImGuiKey_GamepadR2; break;
                default: break;
            }
            nav++;
            if (up != ImGuiKey_None) { OvEv e = {}; e.kind = EV_PAD_BUTTON; e.a = up; e.b = 0; push(e); }
            if (k != ImGuiKey_None) { OvEv e = {}; e.kind = EV_PAD_BUTTON; e.a = k; e.b = 1; push(e); }
            up = k;
        }
    }
    replayInput(io);
    }
    else
    {
        io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);   /* toasts only: nothing hovers */
    }

    if (open && !wasOpen)
    {
        wasOpen = true;
        const int tab = SDL_AtomicSet(&gWantTab, -1);
        ovUiOpened(tab, SDL_AtomicGet(&gWantPage));
    }

    ImGui_ImplOpenGL3_NewFrame();
    ImGui::NewFrame();
    int keepOpen = 1;
    if (open)
    {
        ovUiRun(&snap, &keepOpen);
        rightStickScroll(io.DeltaTime);
    }
    if (SDL_getenv("GE_OVERLAY_NAV") != nullptr)
    {   /* tests: where the navigation is */
        ImGuiContext &g = *ImGui::GetCurrentContext();
        static ImGuiID lastId = 1; static ImGuiWindow *lastW = (ImGuiWindow *) 1; static bool lastDown;
        const bool down = ImGui::IsKeyDown(ImGuiKey_GamepadDpadDown);
        if (g.NavId != lastId || g.NavWindow != lastW || down != lastDown)
        {
            portConLogf("ge: overlay nav: window=%s id=%08x dpadDown=%d navActive=%d cursorVisible=%d focused=%s\n",
                        g.NavWindow ? g.NavWindow->Name : "-", g.NavId, down, io.NavActive, g.NavCursorVisible,
                        g.NavWindow ? "y" : "n");
            lastId = g.NavId; lastW = g.NavWindow; lastDown = down;
        }
    }
    ov::chatDraw(snap, open);   /* bottom left, over the game */
    bannerDraw();               /* online: WAITING FOR <player> */
    ov::drawLayers(open);
    if (capture && ImGui::IsMousePosValid())
    {
        ov::crosshair(ImGui::GetForegroundDrawList(), io.MousePos, ov::S(13), ov::CROSSHAIR);
    }
    ImGui::Render();

    /* onto the window, whatever framebuffer the renderer left bound */
    GLint fbo = 0;
    glGetIntegerv(0x8CA6 /* GL_DRAW_FRAMEBUFFER_BINDING */, &fbo);
    if (fbo != 0) glBindFramebuffer(0x8CA9 /* GL_DRAW_FRAMEBUFFER */, 0);
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
    if (fbo != 0) glBindFramebuffer(0x8CA9, (GLuint) fbo);

    if (!keepOpen)
    {
        portOverlayClose();
    }
}

extern "C" int portOverlayCapturesInput(void)
{
    return capturingNow() ? 1 : 0;
}

extern "C" int portOverlayBlocksInput(int anyButtonHeld)
{
    if (capturingNow())
    {
        gGate = 1;
        return 1;
    }
    if (gGate && anyButtonHeld)
    {
        return 1;   /* the button that closed it (or any held then) is not the game's yet */
    }
    gGate = 0;
    return 0;
}

/* ---- the kit for C callers (port_overlay.h) ------------------------------------------------- */

extern "C" int portOverlayToast(const char *title, const char *text, int corner, float seconds)
{
    ov::ToastDesc d;
    d.title = title;
    d.text = text != nullptr ? text : "";
    d.corner = (ov::Corner) corner;
    d.seconds = seconds > 0.0f ? seconds : 4.0f;
    return ov::toast(d);
}

static void buttonKeys(int button, ImGuiKey *pad, ImGuiKey *key)
{
    static const ImGuiKey pads[] = { ImGuiKey_GamepadFaceDown, ImGuiKey_GamepadFaceRight, ImGuiKey_GamepadFaceLeft, ImGuiKey_GamepadFaceUp,
                                     ImGuiKey_GamepadL1, ImGuiKey_GamepadR1, ImGuiKey_GamepadStart, ImGuiKey_GamepadBack };
    static const ImGuiKey keys[] = { ImGuiKey_Enter, ImGuiKey_Escape, ImGuiKey_X, ImGuiKey_F,
                                     ImGuiKey_Q, ImGuiKey_E, ImGuiKey_Enter, ImGuiKey_Tab };
    const int b = button >= 0 && button < 8 ? button : 0;
    *pad = pads[b];
    *key = keys[b];
}

extern "C" int portOverlayToastHold(const char *title, const char *text, int corner, float seconds,
                                    int button, float holdSeconds, const char *holdLabel)
{
    ov::ToastDesc d;
    d.title = title;
    d.text = text != nullptr ? text : "";
    d.corner = (ov::Corner) corner;
    d.seconds = seconds > 0.0f ? seconds : 10.0f;
    buttonKeys(button, &d.hold.pad, &d.hold.key);
    d.holdSeconds = holdSeconds > 0.0f ? holdSeconds : 1.0f;
    d.holdLabel = holdLabel;
    return ov::toast(d);
}

extern "C" int portOverlayOpenHint(int corner, float seconds)
{
    ov::ToastDesc d;
    d.title = "GOLDENEYE MP";
    d.text = "opens the overlay";
    d.corner = (ov::Corner) corner;
    d.seconds = seconds > 0.0f ? seconds : 7.0f;
    d.shortcutKey = ImGuiKey_F1;
    switch (portInputOverlayPadChord())
    {
        case 1: d.shortcutPad[0] = ImGuiKey_GamepadL3; d.shortcutPad[1] = ImGuiKey_GamepadR3; d.shortcutPadCount = 2; break;
        case 2: d.shortcutPadCount = 0; break;   /* GUIDE: no glyph for it; the hint shows F1 */
        default: d.shortcutPad[0] = ImGuiKey_GamepadBack; d.shortcutPad[1] = ImGuiKey_GamepadStart; d.shortcutPadCount = 2; break;
    }
    return ov::toast(d);
}

extern "C" int portOverlayPopup(const char *title, const char *text, const char *const *buttons, int count, int cancelButton)
{
    ov::PopupDesc d;
    d.title = title != nullptr ? title : "";
    d.text = text != nullptr ? text : "";
    for (int i = 0; i < count && i < 4; i++)
    {
        d.buttons[i].label = buttons[i];
        d.buttons[i].primary = i == 0;
    }
    d.buttonCount = count < 4 ? count : 4;
    d.cancelButton = cancelButton;
    return ov::popup(d);
}

extern "C" int portOverlayResult(int id)
{
    return ov::result(id);
}

extern "C" void portOverlayDismiss(int id)
{
    ov::dismiss(id);
}
