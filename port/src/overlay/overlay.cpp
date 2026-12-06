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
#include <string.h>
#include "../../fast3d/glad/glad.h"   /* the renderer's GL loader: the framebuffer binding */
#include "imgui.h"
#include "backends/imgui_impl_opengl3.h"
#include "port_overlay.h"
#include "ov_bridge.h"
#include "overlay_theme.h"

extern "C" void portConLogf(const char *fmt, ...);   /* port_console.c */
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
bool gPadBack, gPadStart;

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
        case SDLK_a: return ImGuiKey_A;
        case SDLK_c: return ImGuiKey_C;
        case SDLK_v: return ImGuiKey_V;
        case SDLK_x: return ImGuiKey_X;
        case SDLK_y: return ImGuiKey_Y;
        case SDLK_z: return ImGuiKey_Z;
        default: return ImGuiKey_None;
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
    bool open = SDL_AtomicGet(&gOpen) != 0;

    /* SDL sends SDL_TEXTINPUT only while text input is on: on while the overlay
     * is up (so its fields can be typed in), back off when it closes unless the
     * console or the game's own name entry still wants it */
    if (ev->type == SDL_KEYDOWN && ev->key.keysym.sym == SDLK_F1 && !ev->key.repeat)
    {
        open = !open;   /* this event toggles it below: text input follows */
    }
    syncTextInput(open);
    open = SDL_AtomicGet(&gOpen) != 0;

    switch (ev->type)
    {
        case SDL_KEYDOWN:
        case SDL_KEYUP:
        {
            const bool down = ev->type == SDL_KEYDOWN;
            if (ev->key.keysym.sym == SDLK_F1)
            {
                if (down && !ev->key.repeat)
                {
                    if (open) portOverlayClose(); else portOverlayOpen(-1, -1);
                }
                return 1;
            }
            if (!open)
            {
                return 0;
            }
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
            if (!open)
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
            if (!open) return 0;
            { OvEv e = {}; e.kind = EV_MOUSE_POS; e.fx = (float) ev->motion.x; e.fy = (float) ev->motion.y; push(e); }
            return 1;
        case SDL_MOUSEBUTTONDOWN:
        case SDL_MOUSEBUTTONUP:
            if (!open) return 0;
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
            if (!open) return 0;
            { OvEv e = {}; e.kind = EV_WHEEL; e.fx = (float) ev->wheel.x; e.fy = (float) ev->wheel.y; push(e); }
            return 1;
        case SDL_CONTROLLERBUTTONDOWN:
        case SDL_CONTROLLERBUTTONUP:
        {
            const bool down = ev->type == SDL_CONTROLLERBUTTONDOWN;
            const int b = ev->cbutton.button;
            if (b == SDL_CONTROLLER_BUTTON_BACK) gPadBack = down;
            if (b == SDL_CONTROLLER_BUTTON_START) gPadStart = down;
            if (down && (b == SDL_CONTROLLER_BUTTON_GUIDE
                         || ((b == SDL_CONTROLLER_BUTTON_BACK || b == SDL_CONTROLLER_BUTTON_START) && gPadBack && gPadStart)))
            {
                if (open) portOverlayClose(); else portOverlayOpen(-1, -1);
                return 0;
            }
            if (open)
            {
                const ImGuiKey k = padKey(b);
                if (k != ImGuiKey_None)
                {
                    OvEv e = {}; e.kind = EV_PAD_BUTTON; e.a = k; e.b = down; push(e);
                }
            }
            return 0;   /* observed, not eaten: the pad code tracks controllers through these */
        }
        case SDL_CONTROLLERAXISMOTION:
            if (open && ev->caxis.axis <= SDL_CONTROLLER_AXIS_LEFTY)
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
            }
            return 0;
        case SDL_WINDOWEVENT:
            if (ev->window.event == SDL_WINDOWEVENT_FOCUS_GAINED || ev->window.event == SDL_WINDOWEVENT_FOCUS_LOST)
            {
                OvEv e = {}; e.kind = EV_FOCUS; e.a = ev->window.event == SDL_WINDOWEVENT_FOCUS_GAINED; push(e);
            }
            return 0;
        default:
            return 0;
    }
}

extern "C" void portOverlayRender(void *window)
{
    static bool wasOpen;
    const bool open = SDL_AtomicGet(&gOpen) != 0;

    if (!open)
    {
        if (wasOpen)
        {
            wasOpen = false;
            lockQ(); gQueueLen = 0; unlockQ();   /* nothing typed while closed reaches the next opening */
            if (gImInit)
            {
                ImGui::GetIO().ClearInputKeys();
            }
        }
        return;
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
    io.MouseDrawCursor = false;   /* the theme draws GE's crosshair */
    replayInput(io);

    if (!wasOpen)
    {
        wasOpen = true;
        const int tab = SDL_AtomicSet(&gWantTab, -1);
        ovUiOpened(tab, SDL_AtomicGet(&gWantPage));
    }

    OvSnapshot snap;
    ovBridgeGet(&snap);

    ImGui_ImplOpenGL3_NewFrame();
    ImGui::NewFrame();
    int keepOpen = 1;
    ovUiRun(&snap, &keepOpen);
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

extern "C" int portOverlayBlocksInput(int anyButtonHeld)
{
    if (SDL_AtomicGet(&gOpen))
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
