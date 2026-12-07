/**
 * port_overlay.h - the GoldeneyeMP overlay: a Dear ImGui shell drawn over the
 * running game (F1, or BACK + START / GUIDE on a controller).
 *
 * Threads (see port/src/overlay/overlay.cpp):
 *   main    the SDL event pump hands every event to portOverlayOnEvent first
 *   sim     pcsched's pump calls portOverlaySimTick: the UI's commands reach
 *           the netcode there, and the netcode's state is copied for the UI
 *   render  portOverlayRender draws the shell just before the buffer swap
 * While it is open the game gets neutral controller input
 * (portOverlayBlocksInput) and the mouse is released.
 */
#ifndef PORT_OVERLAY_H
#define PORT_OVERLAY_H

#ifdef __cplusplus
extern "C" {
#endif

enum
{
    PORT_OVERLAY_TAB_ONLINE = 0,       /* rooms, hosting, the lobby */
    PORT_OVERLAY_TAB_GAME,             /* the match's options: the host edits, guests read */
    PORT_OVERLAY_TAB_PLAYER,           /* name, character, the player's own options */
    PORT_OVERLAY_TAB_SETTINGS,         /* the port's settings */
    PORT_OVERLAY_TAB_COUNT
};
/* ONLINE / GAME / PLAYER show only in internet play: MULTIPLAYER > INTERNET
 * turned it on (port_mpentry.c), or a room is joined / being joined; else the
 * overlay is SETTINGS alone. Any thread. */
void portOverlaySetInternet(int on);
int  portOverlayInternet(void);

enum
{
    PORT_OVERLAY_PAGE_FIND = 0,   /* ONLINE: the room list */
    PORT_OVERLAY_PAGE_HOST,       /* ONLINE: open a room */
    PORT_OVERLAY_PAGE_CHARS = 16, /* PLAYER: the character picker */
    PORT_OVERLAY_PAGE_OSK = 17    /* tests: PLAYER with the keyboard open on the name */
};

enum   /* where a toast shows (ov::Corner) */
{
    PORT_OVERLAY_TOP_RIGHT = 0,
    PORT_OVERLAY_TOP_LEFT,
    PORT_OVERLAY_BOTTOM_RIGHT,
    PORT_OVERLAY_BOTTOM_LEFT,
    PORT_OVERLAY_TOP_CENTRE,
    PORT_OVERLAY_BOTTOM_CENTRE
};

int  portOverlayIsOpen(void);
int  portOverlayCapturesInput(void);   /* the overlay, or a popup / sidebar on its own, takes input */

/* any thread: a toast / a popup (first button is the main one; B / Esc answers
 * cancelButton, -1 = they do nothing). Each returns an id for portOverlayResult:
 * -1 no answer yet, -2 closed without one, else the button's index. */
int  portOverlayToast(const char *title, const char *text, int corner, float seconds);
/* any thread: a banner across the top of the screen until set to NULL (online:
 * WAITING FOR <player>) */
void portOverlaySetBanner(const char *text);
int  portOverlayPopup(const char *title, const char *text, const char *const *buttons, int count, int cancelButton);

enum   /* a toast's button, in the glyphs of the device in use (keyboard: the key beside) */
{
    PORT_OVERLAY_BTN_ACCEPT = 0,   /* A (Enter) */
    PORT_OVERLAY_BTN_CANCEL,       /* B (Esc) */
    PORT_OVERLAY_BTN_X,            /* X (X) */
    PORT_OVERLAY_BTN_Y,            /* Y (F) */
    PORT_OVERLAY_BTN_LB,           /* LB (Q) */
    PORT_OVERLAY_BTN_RB,           /* RB (E) */
    PORT_OVERLAY_BTN_START,        /* START (Enter) */
    PORT_OVERLAY_BTN_BACK          /* BACK / SELECT (Tab) */
};
/* any thread: a toast with a hold ring: hold utton for holdSeconds and
 * portOverlayResult answers 1 (-2 if it timed out). seconds = how long it waits. */
int  portOverlayToastHold(const char *title, const char *text, int corner, float seconds,
                          int button, float holdSeconds, const char *holdLabel);
/* any thread: "press <the shortcut> to open the overlay", as the device in use
 * shows it (F1, or the pad shortcut chosen in Settings) */
int  portOverlayOpenHint(int corner, float seconds);
int  portOverlayResult(int id);
void portOverlayDismiss(int id);
void portOverlayOpen(int tab, int page);   /* any thread */
void portOverlayClose(void);               /* any thread */

/* main thread, every SDL event before the game's handling: 1 = eaten */
int  portOverlayOnEvent(const void *sdlEvent);

/* render thread, before SDL_GL_SwapWindow; window = the SDL_Window */
void portOverlayRender(void *window);

/* sim thread, once per pump (pcsched.c) */
void portOverlaySimTick(void);

/* sim thread: neutral controller input while the overlay is open, and until
 * every button held when it closed has been let go */
int  portOverlayBlocksInput(int anyButtonHeld);

/* front.c, every menu frame: */
void portOverlaySetSoloMission(int inSoloMission);   /* HOST / JOIN wait for the menus */
int  portOverlayTakeMpSetup(void);                    /* 1 once after the overlay got us into a lobby, or chose LOCAL */
/* the overlay's GAME / PLAYER / SETTINGS changes run here, and their rows are
 * read; inStage: a mission or match runs; inFrontMenus: the folder screens */
void portOverlayMenuTick(int inStage, int inFrontMenus);

#ifdef __cplusplus
}
#endif

#endif /* PORT_OVERLAY_H */
