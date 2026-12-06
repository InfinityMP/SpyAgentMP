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
    PORT_OVERLAY_TAB_ONLINE = 0,
    PORT_OVERLAY_TAB_COUNT
};

enum
{
    PORT_OVERLAY_PAGE_FIND = 0,   /* ONLINE: the room list */
    PORT_OVERLAY_PAGE_HOST        /* ONLINE: open a room */
};

int  portOverlayIsOpen(void);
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
int  portOverlayTakeMpSetup(void);                    /* 1 once after the overlay got us into a lobby */

#ifdef __cplusplus
}
#endif

#endif /* PORT_OVERLAY_H */
